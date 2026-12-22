#include "pacing_probe.h"
#include "pacing/pacing_driver.h"
#include <vector>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iomanip>

namespace sfr::pacing {
bool probe_enabled() {
    static const bool enabled = [] {
        const char* text = std::getenv("SFR_INTERP_PACING");
        return text && *text == '1';
    }();
    return enabled;
}

struct PacingProbe::State {
    PacingDriver driver_;
    double logged_hz_ = -1;
    // Since the last report (every 5 s of racing).
    double window_start_ = 0;
    PacingDriver::Counters counters_at_start_{};
    uint64_t frames_ = 0, plans_ = 0, planned_blends_ = 0, planned_reals_ = 0;
    uint32_t last_blends_ = 0;
    std::vector<double> intervals_, late_, hold_;
    void display(double hz, std::ostream& log);
    void arrive(double now, uint64_t frame, bool racing, std::ostream& log);
    void report(double now, std::ostream& log);
};

PacingProbe::PacingProbe() : state_(std::make_unique<State>()) {}
PacingProbe::~PacingProbe() = default;
void PacingProbe::display(double hz, std::ostream& log) { state_->display(hz, log); }
void PacingProbe::arrive(double now, uint64_t frame, bool racing, std::ostream& log) { state_->arrive(now, frame, racing, log); }
uint32_t PacingProbe::planned_blends() const { return state_->last_blends_; }

void PacingProbe::State::display(double hz, std::ostream& log) {
    // SFR_INTERP_PACING_HZ=<rate>: plan as for a display of that rate (his
    // CORE_LIVE_REFRESH_HZ), to see a faster screen's plan on this one.
    static const double forced = [] {
        const char* text = std::getenv("SFR_INTERP_PACING_HZ");
        return text ? std::strtod(text, nullptr) : 0.0;
    }();
    if (forced > 0) hz = forced;
    if (!(hz > 0)) return;
    driver_.display(hz, forced > 0 ? PacingDriver::Source::forced : PacingDriver::Source::reported);
    if (std::abs(hz - logged_hz_) <= 0.01 * hz) return;
    logged_hz_ = hz;
    log << "INTERP_PACING_DISPLAY hz=" << std::fixed << std::setprecision(3) << hz << std::defaultfloat
        << " real_only=" << int(driver_.real_only()) << '\n';
}

void PacingProbe::State::arrive(double now, uint64_t frame, bool racing, std::ostream& log) {
    driver_.logic_frame(now, frame, racing);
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
    }
    ++frames_;
    if (driver_.logic_interval() > 0) intervals_.push_back(driver_.logic_interval());
    if (driver_.arrival_late_sample() >= 0) late_.push_back(driver_.arrival_late_sample());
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
}
