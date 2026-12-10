// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// From knuckleslee's windows-core/src/live/pacing_driver.h (PR #467); only the namespace and include paths changed.
// Time-based image scheduling. Pure: seconds in, slots out; the clock belongs to the caller.
// Display time D shows logic time D-L, L = one logic step + TimePolicy::margin(), so between recorded frame N and newest frame N+1 a
// slot has t = (D - L - time(N))*60. Every display slot belongs to exactly one pair: t in [real_snap, 1+real_snap).
#include "display_info.h"
#include "pacing_policy.h"
#include <functional>
#include <stdexcept>
#include <string_view>

namespace sfr::pacing {
inline bool parse_vrr_switch(std::string_view v) {
    if(v.empty() || v=="off")return false;
    if(v=="on")return true;
    throw std::invalid_argument("CORE_LIVE_VRR requires on or off");
}
inline double parse_positive(std::string_view v,const char* message) {
    double out=0;size_t digits=0;bool point=false;double scale=1;
    for(const char c:v) {
        if(c=='.' && !point){point=true;continue;}
        if(c<'0' || c>'9' || digits>12)throw std::invalid_argument(message);
        ++digits;if(point){scale/=10;out+=double(c-'0')*scale;}else out=out*10+double(c-'0');
    }
    if(!digits || !(out>0))throw std::invalid_argument(message);
    return out;
}
inline double parse_refresh_hz(std::string_view v) {return parse_positive(v,"CORE_LIVE_REFRESH_HZ requires a positive rate");}
inline RefreshRange parse_vrr_range(std::string_view v) {
    const auto dash=v.find('-');
    if(dash==v.npos)throw std::invalid_argument("CORE_LIVE_VRR_RANGE requires min-max");
    const RefreshRange out{parse_positive(v.substr(0,dash),"CORE_LIVE_VRR_RANGE requires min-max"),parse_positive(v.substr(dash+1),"CORE_LIVE_VRR_RANGE requires min-max")};
    if(out.min_hz>=out.max_hz)throw std::invalid_argument("CORE_LIVE_VRR_RANGE requires min below max");
    return out;
}

// A panel can do more than the mode Windows runs it at; nothing flips faster than that mode.
inline RefreshRange vrr_range_in_mode(RefreshRange panel,double mode_hz) {
    if(mode_hz>0)panel.max_hz=std::min(panel.max_hz,mode_hz);
    return panel;
}

// The oldest image waiting for its Present. next_issue<0: nothing behind it. An image whose refresh has gone, or is too close
// to reach, gives way when there is a next one: shown a refresh late it would only make that one late too.
enum class ImageTurn:uint8_t {wait,drop,show};
inline ImageTurn image_turn(double now,double issue,double target,double next_issue) {
    if(now<issue)return ImageTurn::wait;
    const double last_call=target-0.0005;
    if(next_issue>=0 && (now>=next_issue || (issue<last_call && now>=last_call)))return ImageTurn::drop;
    return ImageTurn::show;
}

class PacingDriver {
public:
    static constexpr size_t capacity=6,recent_window=16,clock_window=32;
    static constexpr uint32_t reanchor_after=3,flip_run_needed=30,max_flip_lag=2;
    // overrun: blends may push the next logic frame's turn back this far. Its update only ever waits for the frame before it.
    static constexpr double logic=TimePolicy::logic_seconds,stall_seconds=0.1,overrun_seconds=0.006,real_snap=0.02,late_seconds=0.0005,correction=1.0/256,correction_limit=0.0005,vrr_cap=0.97,clock_tolerance=0.06;
    enum class Source:uint8_t {none,reported,vblank,forced,estimate,composition};
    struct Slot {double t=1,target=0;bool real=false;};
    struct Plan {std::array<Slot,capacity> slots{};uint32_t count=0;};
    struct Counters {uint64_t blends=0,reals=0,skip_passed=0,skip_budget=0,real_dropped=0,late=0,reanchors=0,slots=0,skip_budget_cpu=0,skip_budget_gpu=0,skip_budget_capacity=0;};
    // queued: Present(1) is issued during the refresh before its own; otherwise the call itself is the image.
    void present_model(bool queued) {queued_=queued;}
    // Returns true when the rate or mode changed. hz<=0: this source knows nothing, what was known stays.
    bool display(double hz,Source source) {
        if(!(hz>0) || !std::isfinite(hz))return false;
        const bool changed=vrr_ || !have_rate_ || std::abs(hz*period_-1)>0.001;
        source_=source;if(!changed)return false;
        vrr_=false;have_rate_=true;period_=1/hz;policy_.display(hz);anchored_=vblanked_=false;have_last_=false;clock_=Deltas{};
        return true;
    }
    // False when the range cannot carry VRR pacing: the caller stays in fixed mode.
    bool vrr(double min_hz,double max_hz,Source source) {
        const double cap=max_hz*vrr_cap;
        if(!(min_hz>0) || !std::isfinite(cap) || cap<min_hz)return false;
        if(vrr_ && std::abs(cap*period_-1)<=0.001 && min_hz==min_hz_)return true;
        vrr_=true;have_rate_=true;min_hz_=min_hz;period_=1/cap;source_=source;policy_.display(cap,min_hz,cap);anchored_=vblanked_=false;
        return true;
    }
    // The composition clock, about once a second. One that disagrees with the monitor's rate belongs to another monitor.
    void vblank(double period,double last) {
        if(vrr_ || !(period>0) || !std::isfinite(period) || !std::isfinite(last))return;
        if(!have_rate_ || source_==Source::estimate || source_==Source::none)display(1/period,Source::vblank);
        if(std::abs(period/period_-1)>0.01)return;
        if(source_!=Source::forced)period_=period;
        // With the desktop idle this clock moves once a second and not always on its own lattice (measured): it may steer the
        // phase, not move the slots by a large part of a refresh at once.
        if(!anchored_ || !vblanked_)anchor_=last;
        else {double error=last-anchor_;error-=std::round(error/period_)*period_;anchor_+=error/8;}
        anchored_=vblanked_=true;
    }
    // Every look at the composition clock, as often as is cheap. The mode Windows reports need not be what images leave at: a
    // window that is not flipped directly is composed, and that was seen at 60 Hz under a 144 Hz mode (the i7, a 60 Hz USB
    // display beside it). Deltas that are no multiple of the mode's refresh mean this clock is another one; then its own rate
    // is the display, until refreshes of the mode are seen again.
    // direct: the swapchain's frame statistics are moving, so its images flip directly and the mode is what they get.
    void composition(double last,bool direct=false) {
        if(vrr_ || !have_rate_ || (source_!=Source::reported && source_!=Source::vblank && source_!=Source::composition))return;
        if(direct) {
            if(source_==Source::composition)display(1/mode_period_,mode_source_);
            clock_.count=0;clock_last_=0;return;
        }
        if(!std::isfinite(last) || last<=clock_last_)return;
        const double delta=last-clock_last_;const bool first=clock_last_==0;clock_last_=last;
        if(first || delta>stall_seconds)return;
        clock_.add(delta);
        if(clock_.count<clock_.values.size())return;
        if(source_==Source::composition) {
            if(clock_.within(mode_period_,0.1)>=3){display(1/mode_period_,mode_source_);return;}
            if(std::abs(clock_.mean()*period_-1)>0.05)display(1/clock_.mean(),Source::composition);
            return;
        }
        if(clock_.multiples(period_,clock_tolerance)>=clock_.values.size()/2)return;
        mode_period_=period_;mode_source_=source_;display(1/clock_.mean(),Source::composition);
    }
    // How many refreshes after its target a Present reached the screen, as the frame statistics tell. A composed window shows
    // every image a refresh later than a direct flip, for good: that many may be on their way. A flip that was only missed
    // once is not that, and a Present sent after it would stay late for good. So only a run of them counts.
    void flip_late(double refreshes) {
        const auto late=uint32_t(std::clamp(std::round(refreshes),0.0,double(max_flip_lag)));
        if(late==flip_lag_){flip_run_=0;return;}
        if(++flip_run_>=flip_run_needed){flip_lag_=late;flip_run_=0;}
    }
    uint32_t flip_lag() const {return flip_lag_;}
    // A swapchain wait that really blocked ended at a flip; without a composition clock this is the only phase there is.
    void observed_flip(double at) {
        if(vblanked_ || !grid())return;
        double error=at-anchor_;error-=std::round(error/period_)*period_;anchor_+=error/8;
    }
    void present_interval(double seconds) {
        if(source_!=Source::none && source_!=Source::estimate)return;
        policy_.observe_refresh(seconds);
        if(policy_.refresh().confident()){source_=Source::estimate;have_rate_=true;period_=policy_.refresh().period();}
    }
    void image_cost(double seconds) {policy_.image_cost(seconds);}
    void blend_cost(double seconds) {
        const double overrun=std::max(0.0,seconds-cost());
        policy_.blend_cost(seconds);blend_frame_=frame_;
        // A completed spike is queue debt, not the price of every future blend.
        gpu_free_+=overrun;blend_free_+=overrun;
    }
    void real_submitted(double now) {gpu_free_=std::max(gpu_free_,now+policy_.cost());}
    // A completed queue fence replaces the prediction; it does not change the presentation clock.
    void gpu_idle(double now) {gpu_free_=now;blend_free_=std::min(blend_free_,now);}
    void patch_cost(double seconds) {patch_.add(seconds);}
    // Render-thread time the next logic frame needs before it can arrive: blends may not eat into it.
    void consume_cost(double seconds) {busy_.add(seconds);}
    // measured: the race proper, the only frames the policy learns from.
    void logic_frame(double now,uint64_t frame,bool measured=true) {
        logic_interval_=have_frame_?now-arrival_:0;
        const uint64_t steps=have_frame_ && frame>frame_?frame-frame_:0;
        arrival_late_sample_=steps?std::max(now-(time_+double(steps)*logic),0.0):-1;
        if(!steps || now-arrival_>stall_seconds){time_=now;if(have_frame_)++counters_.reanchors;}
        else {
            const double predicted=time_+double(steps)*logic,error=now-predicted;
            // One update running a whole step long moves nothing: the next starts on schedule. Several in a row and the logic
            // really is somewhere else; following slowly would leave the clock behind for seconds.
            if(std::abs(error)<=logic) {
                outliers_=0;time_=predicted+std::clamp(error*correction,-correction_limit,correction_limit);
                if(measured){late_.add(std::max(error,0.0));policy_.arrival_late(late_.p90());}
            }
            else if(++outliers_<reanchor_after)time_=predicted;
            else {time_=now;outliers_=0;++counters_.reanchors;}
        }
        have_frame_=true;frame_=frame;arrival_=now;
        // A replay that skipped every slot must expire too, or its own stale cost would prevent fresh samples forever.
        if(frame_>=blend_frame_ && frame_-blend_frame_>=TimePolicy::cost_window)policy_.forget_blend_cost();
        // The newest frame's list goes first, whatever else happens. Costs are predictions, not measurements of this
        // work: a debt of more than one logic step is not real, and carried on it would starve the images for seconds.
        gpu_free_=std::max(std::min(gpu_free_,now+logic),now)+policy_.cost();blend_free_=std::min(blend_free_,now+logic);
        if(measured)policy_.logic_frame();
    }
    // The images to present before the next logic frame. blend=false: the newest real image only. on_line: and when the
    // frame would have blended but this pair cannot, that image keeps to the display time of its logic time. Shown at once it
    // would run a whole margin ahead of the images around it, and that is a jolt in a race.
    Plan plan(double now,bool blend=true,bool on_line=false) {
        Plan out;
        if(blend && !real_only())fill(now,out,counters_);
        if(!out.count && on_line && !real_only())line_slot(now,out);
        real_plan_=!out.count;
        if(real_plan_)real_slot(now,out);
        window_end_=time_+policy_.margin()+(1+real_snap)*logic;have_window_=true;
        return out;
    }
    // The first blend plan() would start, without changing anything; <0 when there is none.
    double first_blend(double now) const {
        if(real_only())return -1;
        Plan out;Counters ignored;fill(now,out,ignored);
        return out.count && !out.slots[0].real?out.slots[0].t:-1;
    }
    // Checked again when the work is about to start: everything before it took its own time.
    // patch: its constants are still to be written here; the first blend's usually are by the time it starts.
    bool admit(Slot& slot,double now,bool patch=true) {
        if(slot.real) {
            // A paid image that only just missed its refresh takes the next one, unless the next frame can reach that too.
            const double ready=real_ready(now);
            if(ready<=slot.target+1e-9)return true;
            slot.target=next_slot(ready,period_);
            if(grid() && slot.target>=arrival_+logic+policy_.cost()){++counters_.skip_passed;return false;}
            return true;
        }
        const double submit=std::max(now,blend_free_)+(patch?patch_.p90():0),ready=std::max(submit,gpu_free_)+cost();
        if(ready>slot.target+1e-9){++counters_.skip_passed;return false;}
        if(submit>cpu_limit() || ready>gpu_limit()){
            ++counters_.skip_budget;
            if(submit>cpu_limit())++counters_.skip_budget_cpu;else ++counters_.skip_budget_gpu;
            return false;
        }
        return true;
    }
    void started(const Slot& slot,double now) {
        gpu_free_=blend_free_=std::max(std::max(now,gpu_free_),blend_free_)+cost();
        ++counters_.blends;last_target_=slot.target;have_last_=true;last_real_=false;
    }
    void real_queued(const Slot& slot) {++counters_.reals;last_target_=slot.target;have_last_=true;last_real_=real_plan_;}
    void slot_lost() {++counters_.skip_passed;}
    // When the Present call for an image should be made: past the refresh before its own, so the swapchain cannot show it there.
    double issue(double target) const {
        if(!queued_ || !grid())return target;
        return target-period_+std::min(0.0005,period_/4);
    }
    void presented(double target,double at) {
        if(at>target+late_seconds)++counters_.late; // The exact model wakes just after its target by design.
        if(!anchored_ && !vrr_ && have_rate_){anchor_=target;anchored_=true;}
    }
    // Where an image issued at `at` lands: frames.csv's clock, not the time of the Present call.
    double shown(double target,double at) const {
        if(at<=target || !grid())return std::max(target,at);
        return anchor_+std::ceil((at-anchor_)/period_-1e-9)*period_;
    }
    double expected_arrival() const {return time_+logic;}
    double clock() const {return time_;}
    double cpu_limit() const {return gpu_limit()-busy_.mean();}
    double gpu_limit() const {return time_+logic+overrun_seconds;}
    const Counters& counters() const {return counters_;}
    bool real_only() const {return policy_.real_only();} // Display <=61 Hz, never a GPU-load fallback.
    bool is_vrr() const {return vrr_;}
    double cost() const {return policy_.blend_cost();}
    double blend_p50() const {return policy_.blend_p50();}
    double blend_p90() const {return policy_.blend_p90();}
    double real_p50() const {return policy_.real_p50();}
    double real_p90() const {return policy_.cost();}
    double busy_mean() const {return busy_.mean();}
    // Negative means there was no preceding frame to predict this arrival from.
    double arrival_late_sample() const {return arrival_late_sample_;}
    double logic_interval() const {return logic_interval_;}
    double late_p90() const {return policy_.arrival_late();}
    double margin_target() const {return policy_.margin_needed()+policy_.arrival_late();}
    double margin() const {return policy_.margin();}
    double latency() const {return policy_.latency();}
    double refresh_hz() const {return have_rate_?1/period_:0;}
    Source source() const {return source_;}
    static const char* source_name(Source s) {
        constexpr const char* names[]={"none","display","vblank","override","estimate","composition"};return names[size_t(s)];
    }
private:
    struct Recent {
        std::array<double,recent_window> values{};size_t next=0;
        void add(double v) {if(!(v>=0) || !std::isfinite(v))return;values[next]=v;next=(next+1)%values.size();}
        double mean() const {double sum=0;for(const double v:values)sum+=v;return sum/double(values.size());}
    };
    struct Deltas {
        std::array<double,clock_window> values{};size_t next=0,count=0;
        void add(double v) {values[next]=v;next=(next+1)%values.size();count=std::min(count+1,values.size());}
        double mean() const {double sum=0;for(const double v:values)sum+=v;return sum/double(values.size());}
        size_t multiples(double period,double tolerance) const {size_t n=0;for(const double v:values)n+=std::abs(v-std::round(v/period)*period)<tolerance*period;return n;}
        size_t within(double period,double tolerance) const {size_t n=0;for(const double v:values)n+=std::abs(v/period-1)<tolerance;return n;}
    };
    double slot_step() const {return period_;}
    // A refresh lattice worth planning against. An estimated rate has no phase, and its period moves under any lattice.
    bool grid() const {return !vrr_ && have_rate_ && anchored_ && source_!=Source::estimate && source_!=Source::composition;}
    // When the newest real image is ready; a Present is queued behind the GPU anyway, so no backlog can make it later.
    double real_ready(double now) const {return std::max(now,std::min(gpu_free_,now+policy_.cost()));}
    double snap(double d) const {return anchor_+std::round((d-anchor_)/period_)*period_;}
    double next_slot(double at,double step) const {
        if(!grid())return have_last_?std::max(at,last_target_+step):at;
        const double from=have_last_?last_target_:anchor_;
        // Every k-th refresh counts from the last image, on the refresh lattice as it is known now.
        const double ticks=std::ceil((at-from)/step-1e-9);
        const double d=snap(from+(have_last_?std::max(1.0,ticks):ticks)*step);
        return d<at-1e-7?snap(d+step):d;
    }
    void fill(double now,Plan& out,Counters& c) const {
        const double zero=time_+policy_.margin(),end=zero+(1+real_snap)*logic,step=slot_step();
        // Clock correction and margin both move the window: it starts where the last one ended, so no slot falls between.
        const double first=std::max(zero,have_window_?std::min(zero+real_snap*logic,window_end_):zero+real_snap*logic);
        double blend_free=blend_free_,gpu=gpu_free_;
        double d=next_slot(vrr_?std::max(first,now):first,step);
        for(;d<end;d=vrr_?d+step:snap(d+step)) {
            ++c.slots;
            if(out.count==capacity){++c.skip_budget;++c.skip_budget_capacity;continue;}
            if(d<now){++c.skip_passed;continue;}
            const double submit=std::max(now,blend_free)+(out.count?patch_.p90():0),ready=std::max(submit,gpu)+cost();
            if(vrr_ && ready>d)d=ready; // No refresh lattice to miss: a free cadence just moves.
            if(d>=end)break;
            const double x=(d-zero)*60;
            if(x>=1-real_snap) {
                // Its blit needs the back buffer of the image before: not worth holding up the next frame for.
                if(gpu>d)++c.skip_passed;else if(now>cpu_limit()){++c.skip_budget;++c.skip_budget_cpu;}else out.slots[out.count++]={1,d,true};
                break;
            }
            if(ready>d){++c.skip_passed;continue;}
            if(submit>cpu_limit() || ready>gpu_limit()){
                ++c.skip_budget;
                // Match the admission check's CPU-first order when both limits are exceeded.
                if(submit>cpu_limit())++c.skip_budget_cpu;else ++c.skip_budget_gpu;
                continue;
            }
            out.slots[out.count++]={std::clamp(x,0.0,1.0),d,false};
            blend_free=gpu=ready;
        }
    }
    void line_slot(double now,Plan& out) {
        ++counters_.slots;
        const double at=time_+policy_.margin()+logic,ready=real_ready(now);
        double d=grid()?snap(at):at;
        if(d<ready || (have_last_ && d<=last_target_+1e-9))d=next_slot(std::max(ready,at),period_);
        out.slots[out.count++]={1,d,true};
    }
    void real_slot(double now,Plan& out) {
        ++counters_.slots;
        // A real image is issued at once, so a real target further away than this only ever came from a worst-case cost now gone.
        if(last_real_)last_target_=std::min(last_target_,now+period_+policy_.cost());
        const double ready=real_ready(now),d=next_slot(ready,period_);
        // Nothing queued ahead: if the next frame can reach the same refresh, this image gives way instead of adding a
        // refresh of latency for good (59.94 Hz against 60 Hz logic: one image every 16.7 s).
        if(grid() && d>=arrival_+logic+policy_.cost()){++counters_.real_dropped;return;}
        out.slots[out.count++]={1,d,true};
    }
    TimePolicy policy_;
    Counters counters_;
    RecentCosts patch_,late_;
    Recent busy_;
    Deltas clock_;
    Source source_=Source::none;
    Source mode_source_=Source::reported;
    uint64_t frame_=0,blend_frame_=0;
    uint32_t outliers_=0,flip_lag_=0,flip_run_=0;
    double time_=0,arrival_=0,period_=TimePolicy::logic_seconds,anchor_=0,min_hz_=0,last_target_=0,window_end_=0,gpu_free_=0,blend_free_=0,clock_last_=0,mode_period_=0;
    double arrival_late_sample_=-1,logic_interval_=0;
    bool have_frame_=false,have_rate_=false,anchored_=false,vblanked_=false,have_last_=false,have_window_=false,last_real_=false,real_plan_=false,vrr_=false,queued_=false;
};
}
