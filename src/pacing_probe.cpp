#include "pacing_probe.h"
#include "pacing/pacing_driver.h"
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <iomanip>
#include <mutex>

namespace sfr::pacing {
bool present_enabled() {
    static const bool enabled = [] {
        const char* text = std::getenv("SFR_INTERP_PRESENT");
        return text && *text == '1';
    }();
    return enabled;
}

bool probe_enabled() {
    static const bool enabled = [] {
        const char* text = std::getenv("SFR_INTERP_PACING");
        return (text && *text == '1') || present_enabled();
    }();
    return enabled;
}

namespace {
PacingDriver::Slot to_driver(const PaceSlot& slot) { return {slot.t, slot.target, slot.real}; }
PaceSlot from_driver(const PacingDriver::Slot& slot) { return {slot.t, slot.target, slot.real}; }
}

struct PacingProbe::State {
    PacingDriver driver_;
    double logged_hz_ = -1, reported_hz_ = -1;
    // The rate: the guest's thread reports the mode and the composition
    // clock's vblank (display, vblank), the present thread every look at that
    // clock (composition). Each may change the rate and its clock.
    std::mutex rate_mutex_;
    // Since the last report (every 5 s of racing).
    double window_start_ = 0;
    PacingDriver::Counters counters_at_start_{};
    uint64_t frames_ = 0, plans_ = 0, planned_blends_ = 0, planned_reals_ = 0;
    uint32_t last_blends_ = 0;
    std::vector<double> intervals_, late_, hold_;
    // Presenting (SFR_INTERP_PRESENT).
    bool presenting_ = false, queued_ = false;
    double arrival_ = 0;
    std::deque<PaceEntry> queue_;
    struct Sent {
        uint32_t count = 0;
        double target = 0;
    };
    std::array<Sent, 64> sent_{};
    uint32_t last_flip_count_ = 0;
    uint64_t last_flip_refresh_ = 0;
    double last_call_ = 0;
    struct Shown {
        uint64_t blends = 0, reals = 0, dropped = 0, late_calls = 0, flips = 0, flips_late = 0;
        uint64_t flip_held = 0, direct = 0, composed = 0;  // images held; half seconds of each kind of flip
        std::array<uint64_t, 3> gaps{};  // refreshes between two consecutive flips: 1, 2, 3 or more
        std::vector<double> calls, flip_late, blocked;
    } shown_;
    void display(double hz, std::ostream& log);
    void arrive(double now, uint64_t frame, bool racing, std::ostream& log);
    void report(double now, std::ostream& log);
    void report_present(double now, std::ostream& log);
};

PacingProbe::PacingProbe() : state_(std::make_unique<State>()) {}
PacingProbe::~PacingProbe() = default;
void PacingProbe::display(double hz, std::ostream& log) {
    std::lock_guard lock(state_->rate_mutex_);
    state_->display(hz, log);
}
void PacingProbe::arrive(double now, uint64_t frame, bool racing, std::ostream& log) { state_->arrive(now, frame, racing, log); }
uint32_t PacingProbe::planned_blends() const { return state_->last_blends_; }

void PacingProbe::presenting(bool queued) {
    state_->presenting_ = true;
    state_->queued_ = queued;
    state_->driver_.present_model(queued);
}
bool PacingProbe::is_presenting() const { return state_->presenting_; }
bool PacingProbe::real_only() const { return !(state_->driver_.refresh_hz() > 0) || state_->driver_.real_only(); }
double PacingProbe::refresh_hz() const { return state_->driver_.refresh_hz(); }
PacePlan PacingProbe::plan(double now, bool blend, bool on_line) {
    const auto plan = state_->driver_.plan(now, blend, on_line);
    PacePlan out;
    for (uint32_t i = 0; i < plan.count && i < out.slots.size(); ++i) out.slots[out.count++] = from_driver(plan.slots[i]);
    return out;
}
bool PacingProbe::admit(PaceSlot& slot, double now, bool patch) {
    auto driver_slot = to_driver(slot);
    const bool admitted = state_->driver_.admit(driver_slot, now, patch);
    slot = from_driver(driver_slot);
    return admitted;
}
void PacingProbe::started(const PaceSlot& slot, double now) { state_->driver_.started(to_driver(slot), now); }
void PacingProbe::real_queued(const PaceSlot& slot) { state_->driver_.real_queued(to_driver(slot)); }
void PacingProbe::slot_lost() { state_->driver_.slot_lost(); }
void PacingProbe::blend_cost(double seconds) { state_->driver_.blend_cost(seconds); }
void PacingProbe::image_cost(double seconds) { state_->driver_.image_cost(seconds); }
void PacingProbe::patch_cost(double seconds) { state_->driver_.patch_cost(seconds); }
void PacingProbe::real_submitted(double now) { state_->driver_.real_submitted(now); }
void PacingProbe::vblank(double period, double last) {
    std::lock_guard lock(state_->rate_mutex_);
    state_->driver_.vblank(period, last);
}

void PacingProbe::enqueue(uint32_t image, uint64_t frame, const PaceSlot& slot) {
    PaceEntry entry;
    entry.image = image;
    entry.frame = frame;
    entry.t = slot.t;
    entry.target = slot.target;
    entry.issue = state_->driver_.issue(slot.target);
    entry.arrival = state_->arrival_;
    entry.real = slot.real;
    state_->queue_.push_back(entry);
}

// His flush_time, one image at a time: the caller presents it, or frees it.
PaceTurn PacingProbe::turn(double now, PaceEntry& entry, bool can_show) {
    auto& queue = state_->queue_;
    if (queue.empty()) return PaceTurn::none;
    entry = queue.front();
    const double next = queue.size() > 1 ? queue[1].issue : -1;
    switch (image_turn(now, entry.issue, entry.target, next)) {
    case ImageTurn::wait:
        return PaceTurn::wait;
    case ImageTurn::drop:
        queue.pop_front();
        state_->driver_.slot_lost();
        ++state_->shown_.dropped;
        return PaceTurn::drop;
    case ImageTurn::show:
        if (!can_show) return PaceTurn::wait;
        break;
    }
    queue.pop_front();
    return PaceTurn::show;
}
double PacingProbe::next_issue() const { return state_->queue_.empty() ? -1 : state_->queue_.front().issue; }
size_t PacingProbe::queued() const { return state_->queue_.size(); }
void PacingProbe::drop_all(std::vector<uint32_t>& images) {
    for (const auto& entry : state_->queue_) {
        images.push_back(entry.image);
        state_->driver_.slot_lost();
        ++state_->shown_.dropped;
    }
    state_->queue_.clear();
}

void PacingProbe::presented(const PaceEntry& entry, double called, double returned, uint32_t count) {
    auto& s = *state_;
    // His present_time: a queued Present returns before its refresh, and is
    // taken as shown at its target unless the call itself came after it.
    s.driver_.presented(entry.target, s.queued_ ? std::max(called, entry.issue) + (entry.target - entry.issue) : returned);
    if (count) s.sent_[count % s.sent_.size()] = {count, entry.target};
    auto& shown = s.shown_;
    if (entry.real) {
        ++shown.reals;
        s.hold_.push_back(called - entry.arrival);
    } else {
        ++shown.blends;
    }
    if (called > entry.issue + 0.001) ++shown.late_calls;
    shown.blocked.push_back(returned - called);
    if (s.last_call_ > 0) shown.calls.push_back(called - s.last_call_);
    s.last_call_ = called;
}

void PacingProbe::flip(uint32_t count, double at, uint64_t refresh) {
    auto& s = *state_;
    if (!count || count == s.last_flip_count_) return;
    const auto& sent = s.sent_[count % s.sent_.size()];
    const double hz = s.driver_.refresh_hz();
    if (sent.count == count && hz > 0) {
        const double late = (at - sent.target) * hz;
        s.driver_.flip_late(late);
        ++s.shown_.flips;
        s.shown_.flip_late.push_back(late);
        if (late >= 0.5) ++s.shown_.flips_late;
    }
    if (s.last_flip_count_ && count == s.last_flip_count_ + 1 && refresh > s.last_flip_refresh_) {
        const uint64_t gap = refresh - s.last_flip_refresh_;
        ++s.shown_.gaps[size_t(std::min<uint64_t>(gap, 3) - 1)];
    }
    s.last_flip_count_ = count;
    s.last_flip_refresh_ = refresh;
}

void PacingProbe::composition(double last, bool direct) {
    std::lock_guard lock(state_->rate_mutex_);
    state_->driver_.composition(last, direct);
}
uint32_t PacingProbe::flip_lag() const { return state_->driver_.flip_lag(); }
void PacingProbe::flip_held() { ++state_->shown_.flip_held; }
void PacingProbe::direct(bool flips_directly) {
    ++(flips_directly ? state_->shown_.direct : state_->shown_.composed);
}

void PacingProbe::State::display(double hz, std::ostream& log) {
    // SFR_INTERP_PACING_HZ=<rate>: plan as for a display of that rate (his
    // CORE_LIVE_REFRESH_HZ), to see a faster screen's plan on this one.
    static const double forced = [] {
        const char* text = std::getenv("SFR_INTERP_PACING_HZ");
        return text ? std::strtod(text, nullptr) : 0.0;
    }();
    if (forced > 0 && !presenting_) hz = forced;
    if (!(hz > 0)) return;
    // Only when the reported mode changes (his pace_poll): the composition
    // clock may have found that images leave at another rate meanwhile.
    if (std::abs(hz - reported_hz_) > 0.001 * hz) {
        reported_hz_ = hz;
        driver_.display(hz, forced > 0 && !presenting_ ? PacingDriver::Source::forced : PacingDriver::Source::reported);
    }
    hz = driver_.refresh_hz();
    if (std::abs(hz - logged_hz_) <= 0.01 * hz) return;
    logged_hz_ = hz;
    log << "INTERP_PACING_DISPLAY hz=" << std::fixed << std::setprecision(3) << hz << std::defaultfloat
        << " real_only=" << int(driver_.real_only()) << '\n';
}

void PacingProbe::State::arrive(double now, uint64_t frame, bool racing, std::ostream& log) {
    driver_.logic_frame(now, frame, racing);
    arrival_ = now;
    last_blends_ = 0;
    if (!racing) {
        window_start_ = 0;
        return;
    }
    if (!window_start_) {
        window_start_ = now;
        counters_at_start_ = driver_.counters();
        frames_ = plans_ = planned_blends_ = planned_reals_ = 0;
        intervals_.clear();
        late_.clear();
        hold_.clear();
        shown_ = {};
    }
    ++frames_;
    if (driver_.logic_interval() > 0) intervals_.push_back(driver_.logic_interval());
    if (driver_.arrival_late_sample() >= 0) late_.push_back(driver_.arrival_late_sample());
    if (presenting_) {
        if (now - window_start_ >= 5) report_present(now, log);
        return;
    }
    // What it would present before the next logic frame, taken as if every
    // image were started and shown on time: the real one now (it is
    // presented at once today), the blends at their targets.
    auto plan = driver_.plan(now);
    ++plans_;
    for (uint32_t i = 0; i < plan.count; ++i) {
        auto& slot = plan.slots[i];
        if (slot.real) {
            ++planned_reals_;
            hold_.push_back(std::max(0.0, slot.target - now));
            driver_.real_queued(slot);
        } else {
            ++planned_blends_;
            ++last_blends_;
            driver_.started(slot, now);
        }
        driver_.presented(slot.target, slot.target);
    }
    if (now - window_start_ >= 5) report(now, log);
}

void PacingProbe::State::report(double now, std::ostream& log) {
    const auto& c = driver_.counters();
    const auto ms = [](double s) { return s * 1000; };
    const auto interval = RecentCosts::percentiles(intervals_.begin(), intervals_.end());
    const auto late = RecentCosts::percentiles(late_.begin(), late_.end());
    const auto hold = RecentCosts::percentiles(hold_.begin(), hold_.end());
    log << "INTERP_PACING frames=" << frames_ << std::fixed << std::setprecision(3)
        << " hz=" << driver_.refresh_hz() << " real_only=" << int(driver_.real_only())
        << " interval_ms_p50=" << ms(interval[0]) << " p90=" << ms(interval[1])
        << " late_ms_p50=" << ms(late[0]) << " p90=" << ms(late[1])
        << " margin_ms=" << ms(driver_.margin())
        << " blends_per_frame=" << (plans_ ? double(planned_blends_) / double(plans_) : 0.0)
        << " reals_per_frame=" << (plans_ ? double(planned_reals_) / double(plans_) : 0.0)
        << " hold_ms_p50=" << ms(hold[0]) << " p90=" << ms(hold[1]) << std::defaultfloat
        << " reanchors=" << (c.reanchors - counters_at_start_.reanchors)
        << " real_dropped=" << (c.real_dropped - counters_at_start_.real_dropped)
        << " skip_passed=" << (c.skip_passed - counters_at_start_.skip_passed) << '\n';
    window_start_ = now;
    counters_at_start_ = c;
    frames_ = plans_ = planned_blends_ = planned_reals_ = 0;
    intervals_.clear();
    late_.clear();
    hold_.clear();
}

// Every 5 s of racing while presenting: what was shown, given up and late.
void PacingProbe::State::report_present(double now, std::ostream& log) {
    const auto& c = driver_.counters();
    const auto& a = counters_at_start_;
    const auto ms = [](double s) { return s * 1000; };
    auto& shown = shown_;
    const auto interval = RecentCosts::percentiles(intervals_.begin(), intervals_.end());
    const auto hold = RecentCosts::percentiles(hold_.begin(), hold_.end());
    const double call_max = shown.calls.empty() ? 0 : *std::max_element(shown.calls.begin(), shown.calls.end());
    const auto calls = RecentCosts::percentiles(shown.calls.begin(), shown.calls.end());
    const auto flip = RecentCosts::percentiles(shown.flip_late.begin(), shown.flip_late.end());
    const double blocked_max = shown.blocked.empty() ? 0 : *std::max_element(shown.blocked.begin(), shown.blocked.end());
    const auto blocked = RecentCosts::percentiles(shown.blocked.begin(), shown.blocked.end());
    const double frames = double(frames_ ? frames_ : 1);
    log << "INTERP_PRESENT frames=" << frames_ << std::fixed << std::setprecision(3)
        << " hz=" << driver_.refresh_hz() << " queued=" << int(queued_) << " real_only=" << int(driver_.real_only())
        << " blends_per_frame=" << double(shown.blends) / frames << " reals_per_frame=" << double(shown.reals) / frames
        << " dropped=" << shown.dropped << " skip_passed=" << (c.skip_passed - a.skip_passed)
        << " skip_budget=" << (c.skip_budget - a.skip_budget) << " real_dropped=" << (c.real_dropped - a.real_dropped)
        << " late_calls=" << shown.late_calls
        << " call_ms_p50=" << ms(calls[0]) << " p90=" << ms(calls[1]) << " max=" << ms(call_max)
        << " present_ms_p90=" << ms(blocked[1]) << " max=" << ms(blocked_max)
        << " hold_ms_p50=" << ms(hold[0]) << " p90=" << ms(hold[1])
        << " interval_ms_p50=" << ms(interval[0]) << " p90=" << ms(interval[1])
        << " margin_ms=" << ms(driver_.margin()) << " blend_ms_p90=" << ms(driver_.blend_p90())
        << " real_ms_p90=" << ms(driver_.real_p90())
        << " flips=" << shown.flips << " flip_late_p50=" << flip[0] << " p90=" << flip[1]
        << " flips_late=" << shown.flips_late << " gap1=" << shown.gaps[0] << " gap2=" << shown.gaps[1]
        << " gap3=" << shown.gaps[2] << " flip_lag=" << driver_.flip_lag() << " flip_held=" << shown.flip_held
        << " direct=" << shown.direct << " composed=" << shown.composed
        << std::defaultfloat << " reanchors=" << (c.reanchors - a.reanchors) << '\n';
    window_start_ = now;
    counters_at_start_ = c;
    frames_ = 0;
    intervals_.clear();
    late_.clear();
    hold_.clear();
    shown_ = {};
}
}
