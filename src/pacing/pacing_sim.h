// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// From knuckleslee's windows-core/src/live/pacing_sim.h (PR #467); only the namespace and include paths changed.
#include "interp_adapt.h"
#include "pacing_driver.h"
#include "pacing_metrics.h"
#include "pacing_policy.h"
#include <deque>
#include <limits>
#include <stdexcept>
#include <vector>

namespace sfr::pacing::pacing_sim {
constexpr double logic_ms=1000.0/60,real_snap=0.02;
class Display {
public:
    // min_hz=0: fixed refresh; otherwise VRR in [min_hz,max_hz]. One queued image, no tearing.
    explicit Display(double max_hz=60,double min_hz=0):max_hz_(max_hz),min_hz_(min_hz) {
        if(!std::isfinite(max_hz) || max_hz<=0 || !std::isfinite(min_hz) || min_hz<0 || min_hz>max_hz)
            throw std::invalid_argument("invalid simulated refresh range");
    }
    double present(double ready_ms) {
        if(min_hz_==0) {
            // Roundoff on a scanout boundary must not add a whole refresh.
            const double tick=std::max(std::ceil(ready_ms*max_hz_/1000-1e-7),tick_+1);
            tick_=tick;return last_ms_=tick*1000/max_hz_;
        }
        const double longest=1000/min_hz_,gap=ready_ms-last_ms_;
        // Below the VRR floor the display repeats the old scanout; these are not new Presents.
        if(gap>longest)last_ms_+=(std::ceil(gap/longest)-1)*longest;
        return last_ms_=std::max(ready_ms,last_ms_+1000/max_hz_);
    }
    double hold_seconds() const {return 1/(min_hz_>0?min_hz_:max_hz_);}
private:
    double max_hz_,min_hz_,last_ms_=0,tick_=0;
};
enum class LoadKind {constant,varying,spikes};
struct Load {
    LoadKind kind=LoadKind::constant;
    double base_ms=1,extra_ms=0;
    uint32_t seed=1,spike_period=120;
    double cost(uint64_t step) {
        if(kind==LoadKind::varying){seed=seed*1664525u+1013904223u;return base_ms+extra_ms*double(seed)/4294967295.0;}
        return base_ms+(kind==LoadKind::spikes && step%spike_period==0?extra_ms:0);
    }
};
struct Images {uint32_t count=1;std::array<double,3> t{1,1,1};};
class CurrentPolicy {
public:
    explicit CurrentPolicy(uint32_t n=2) {
        if(n<1 || n>3)throw std::invalid_argument("current policy requires 1, 2 or 3 images");
        adapt_.images=n;
    }
    Images plan(uint64_t /*step*/,double /*budget_ms*/) const {
        Images out;out.count=adapt_.real_only?1:adapt_.images;
        for(uint32_t k=0;k<out.count;++k)out.t[k]=double(k+1)/double(out.count);
        return out;
    }
    void observe(const interp::AdaptSample& sample) {adapt_.update(sample);}
private:
    interp::Adapt adapt_;
};
struct Result {
    double game_speed_percent=0,images_per_second=0,max_motion_error_ms=0,p99_motion_error_ms=0,mean_margin_ms=0,mean_age_ms=0;
    PacingMetrics::Judder judder;
    uint64_t over_budget_steps=0,real_completed=0,logic_updates=0,real_only_steps=0;
};
// Policy interface: plan(step,budget_ms) -> Images, observe(AdaptSample) for the next step.
// shortcut: serial image work and blocking scanout, add CPU/GPU overlap only with measured queue timings.
template<class Policy> Result run(Display display,Load load,Policy policy,uint64_t steps=3600) {
    if(!steps || !std::isfinite(load.base_ms) || !std::isfinite(load.extra_ms) || load.base_ms<0 || load.extra_ms<0 ||
        !std::isfinite(load.base_ms+load.extra_ms) || (load.kind==LoadKind::spikes && !load.spike_period))
        throw std::invalid_argument("invalid simulated load or duration");
    PacingMetrics metrics;std::vector<double> errors;PacingMetrics::Judder judder;
    double now=0,previous_start=-1,previous_gpu=0,slot=-1,last_present=0;
    for(uint64_t step=1;step<=steps;++step) {
        const double start=now,cost=load.cost(step);
        const auto images=policy.plan(step,std::max(0.0,logic_ms-cost));
        if(images.count<1 || images.count>images.t.size())throw std::invalid_argument("invalid simulated image count");
        // The arrival sample changes the next frame's mode.
        policy.observe({previous_start<0?-1:start-previous_start,previous_gpu,1,true});
        previous_start=start;previous_gpu=cost;now+=cost; // real image rendered before its blends
        for(uint32_t k=0;k<images.count;++k) {
            if(!std::isfinite(images.t[k]) || images.t[k]<0 || images.t[k]>1)throw std::invalid_argument("invalid simulated blend ratio");
            if(k+1<images.count)now+=cost;
            if(images.count>1){slot=std::max(now,slot<0?now:slot+logic_ms/double(images.count));now=display.present(slot);}
            else {slot=-1;now=display.present(now);}
            judder.gap((now-last_present)/1000,display.hold_seconds(),true);last_present=now;
            errors.push_back(std::abs(metrics.present(now/1000,step,images.t[k]).motion_error_ms));
        }
        now=std::max(now,start+logic_ms);
    }
    Result result;result.game_speed_percent=double(steps)*logic_ms/now*100;
    judder.gap((now-last_present)/1000,display.hold_seconds(),false);result.judder=judder;
    result.images_per_second=double(errors.size())*1000/now;
    result.max_motion_error_ms=*std::max_element(errors.begin(),errors.end());
    const size_t p99=size_t(std::ceil(double(errors.size())*0.99))-1;
    std::nth_element(errors.begin(),errors.begin()+p99,errors.end());result.p99_motion_error_ms=errors[p99];
    return result;
}

// Logic history is captured at independent releases, not at GPU completion; blends do not hold up logic.
// GPU work is serial, with priority for real work: no blend starts that would run into the next arrival minus 1 ms.
// shortcut: state capture/history has no CPU or copy cost, measure these costs before game integration.
// The initial older state is at -1/60, newer state 0 at time 0; no warmup samples are discarded.
inline Result run(Display display,Load load,TimePolicy policy,uint64_t steps=3600) {
    if(!steps || !std::isfinite(load.base_ms) || !std::isfinite(load.extra_ms) || load.base_ms<0 || load.extra_ms<0 ||
        !std::isfinite(load.base_ms+load.extra_ms) || (load.kind==LoadKind::spikes && !load.spike_period))
        throw std::invalid_argument("invalid simulated load or duration");
    const double infinity=std::numeric_limits<double>::infinity(),end=double(steps)*logic_ms;
    PacingMetrics metrics;std::vector<double> errors,costs(size_t(steps),0);Result result;
    uint64_t released=0,completed=0,last_real_shown=0;
    double now=0,gpu_done=infinity,last_present=0,last_queued=0,target=0,job_cost=0,margin_sum=0,age_sum=0;
    bool real_job=false;PacingMetrics::Image image,job_image;uint64_t margin_samples=0;
    // Images past their GPU work, on their way to scanout. How many may wait follows what the device's ring gets through in a
    // logic step: a fixed display three, VRR none (the call is the image).
    struct Shown {double at=0;PacingMetrics::Image image;};
    std::array<Shown,4> queue{};size_t queued=0;
    const auto push=[&](double at,const PacingMetrics::Image& shown) {
        last_queued=display.present(at);queue[queued++]={last_queued,shown};image=shown;
    };
    const bool variable=policy.is_vrr();
    while(now<=end+1e-8) {
        if(released<steps && double(released)*logic_ms<=now+1e-8) {
            costs[size_t(released)]=load.cost(released+1);++released;
        }
        if(gpu_done<=now+1e-8) {
            policy.image_cost(job_cost/1000);
            if(real_job) {
                ++completed;policy.logic_frame();if(policy.real_over_budget())++result.over_budget_steps;if(policy.real_only())++result.real_only_steps;
                // Real jobs can fill the queue continuously under overload; finished images must still reach scanout.
                if(completed<released && queued<queue.size()) {
                    const auto real=policy.real_image(now/1000,last_queued/1000,last_real_shown,completed-1);
                    last_real_shown=real.step+1;push(real.expected*1000,{0,real.step,1});
                }
            }
            else push(std::max(now,target),job_image);
            gpu_done=infinity;
        }
        while(queued && queue[0].at<=now+1e-8) {
            const auto& front=queue[0];
            result.judder.gap((front.at-last_present)/1000,display.hold_seconds(),true);
            errors.push_back(std::abs(metrics.present(front.at/1000,front.image.step,front.image.t).motion_error_ms));
            age_sum+=front.at-(double(front.image.step)-1+front.image.t)*logic_ms;
            if(last_present>0)policy.present_interval((front.at-last_present)/1000);
            last_present=front.at;
            for(size_t i=1;i<queued;++i)queue[i-1]=queue[i];
            --queued;
        }
        if(!queued && completed && policy.real_only() && now<end) {
            const auto real=policy.real_image(now/1000,last_present/1000,last_real_shown,completed-1);
            if(real.step>=last_real_shown) {
                last_real_shown=real.step+1;
                push(real.expected*1000,{0,real.step,1});
            }
        }
        if(gpu_done==infinity && now<end) {
            if(completed<released) {
                job_cost=costs[size_t(completed)];gpu_done=now+job_cost;real_job=true;
            } else if(completed && !policy.real_only() && queued<(variable?1u:3u)) {
                // The newest pair is the only one left to blend: its first slot is one margin after the newest frame.
                const double arrival=double(released-1)*logic_ms/1000;
                target=policy.expected(std::max(now/1000,arrival+policy.margin()-policy.cost()),last_queued/1000)*1000;
                const double shown=(target/1000-policy.latency())*60;
                const uint64_t newer=uint64_t(std::max(0.0,std::ceil(shown-1e-9)));
                const double next_arrival=double(released)*logic_ms;
                const bool in_time=released>=steps || now+policy.cost()*1000<=next_arrival-1;
                if(newer<released && target<=end+1e-8 && (in_time || TimePolicy::ratio(target/1000,(double(newer)-1)/60,policy.latency())>=1-real_snap)) {
                    const PacingMetrics::Image slot{0,newer,TimePolicy::ratio(target/1000,(double(newer)-1)/60,policy.latency())};
                    // A slot this close to the newer state shows its finished real image instead of paying for a blend.
                    if(slot.t>=1-real_snap && newer<completed){last_real_shown=newer+1;push(target,{0,newer,1});}
                    else if(in_time){job_image=slot;job_cost=costs[size_t(released-1)];gpu_done=now+job_cost;real_job=false;margin_sum+=policy.margin();++margin_samples;}
                } else if(image.step<completed-1 && completed-1>=last_real_shown) {
                    // This pair made no slot and has none left: its finished real image rather than an empty logic step.
                    const auto real=policy.real_image(now/1000,last_queued/1000,last_real_shown,completed-1);
                    last_real_shown=real.step+1;push(real.expected*1000,{0,real.step,1});
                }
            }
        }
        const double next=std::min({released<steps?double(released)*logic_ms:infinity,gpu_done,queued?queue[0].at:infinity});
        if(next>end+1e-8)break;
        now=next;
    }
    result.mean_margin_ms=margin_samples?margin_sum/double(margin_samples)*1000:0;
    result.mean_age_ms=errors.empty()?0:age_sum/double(errors.size());
    result.game_speed_percent=double(released)*logic_ms/end*100;
    result.judder.gap((end-last_present)/1000,display.hold_seconds(),false);
    result.images_per_second=double(errors.size())*1000/end;
    result.logic_updates=released;result.real_completed=completed;
    if(!errors.empty()) {
        result.max_motion_error_ms=*std::max_element(errors.begin(),errors.end());
        const size_t p99=size_t(std::ceil(double(errors.size())*0.99))-1;
        std::nth_element(errors.begin(),errors.begin()+p99,errors.end());result.p99_motion_error_ms=errors[p99];
    }
    return result;
}

// ---------------------------------------------------------------- what a real swapchain does
// run() above and every WARP run share one assumption: a Present lands on the refresh the mode says. On the i7's 144 Hz mode
// (bench/runs/pace-*, 2026-11-04, GetFrameStatistics and fence times per image) a swapchain did this instead:
//  - The window does not always flip directly. On some runs it was composed on a clock of about 60 Hz whatever the mode said,
//    with the composition clock showing that rate and the frame statistics empty; another window over it gave about 56 flips/s.
//  - One flip per clock tick. A Present lands on the first tick after its call and its GPU work, behind the one before it;
//    a composed window one tick later still, with frame statistics that say so.
//  - The latency object's credit comes back when a Present leaves for the display, not when it is on screen.
//  - With every back buffer on screen or queued, the next GPU work on the queue waits for a flip: real frames too.
class Swapchain {
public:
    // stats: the frame statistics move even though the window is composed (seen with another window over part of it).
    Swapchain(double clock_hz,bool direct,uint32_t buffers=3):period_(1/clock_hz),direct_(direct),buffers_(buffers) {}
    void composed_with_stats() {direct_=true;extra_=1;}
    void clock(double hz) {period_=1/hz;}
    void direct(bool value) {direct_=value;}
    bool direct() const {return direct_;}
    double period() const {return period_;}
    double last_tick(double now) const {return std::floor(now/period_)*period_;}
    bool credit(double now) const {return last_flip_-period_<=now;}
    // Only flipping directly does the swapchain say what is on screen.
    bool flip_pending(double now,uint32_t allowed) const {return direct_ && last_flip_-double(allowed)*period_>now;}
    // When the queue may run again after a Present made at `now`.
    double present(double now,double gpu_ready) {
        const double earliest=std::max(now,gpu_ready);
        double flip=(std::ceil(earliest/period_+1e-9)+double(extra_))*period_;
        if(miss_every_ && !(++count_%miss_every_))flip+=period_; // Now and then the kernel misses one, whatever the timing (measured: 0.4%).
        last_flip_=std::max(flip,last_flip_+period_);
        for(size_t i=0;i+1<queued_.size();++i)queued_[i]=queued_[i+1];
        queued_.back()=last_flip_;
        return last_flip_;
    }
    // A blit needs the next back buffer: when one is free again.
    double buffer_free() const {return buffers_>=queued_.size()+1?0:queued_[queued_.size()-buffers_];}
    void miss_every(uint32_t n) {miss_every_=n;}
private:
    std::array<double,4> queued_{};
    double period_,last_flip_=0;
    bool direct_;
    uint32_t buffers_,miss_every_=0,count_=0,extra_=0;
};
// A guest update's length varies by milliseconds; it starts on schedule whatever the renderer does (measured on the i7).
struct GuestLoad {
    double base=0.008,spread=0.004,busy=0.005,track=0.0025,patch=0.002,cost=0.002;
    uint32_t seed=0x12345678,outlier_every=97;double outlier=0.012;
    double real_spread=0,blend=-1,blend_spike=0;
    uint32_t cost_seed=1,blend_spike_every=0;
    double real_cost() {cost_seed=cost_seed*1664525u+1013904223u;return cost+real_spread*double(cost_seed)/4294967295.0;}
    double blend_cost(uint64_t image) const {return (blend<0?cost:blend)+(blend_spike_every && image%blend_spike_every==0?blend_spike:0);}
    double work(uint64_t step) {
        seed=seed*1664525u+1013904223u;
        return base+spread*double(seed)/4294967295.0+(outlier_every && !(step%outlier_every)?outlier:0);
    }
};
struct CostResult {
    PacingDriver::Counters counters;
    double images_per_second=0,margin=0,worst_lateness=0,worst_real_delay=0;
    uint64_t late=0,real_completed=0;
};
// shortcut: ideal scanout isolates cost admission; use RealRun for compositor/Present back pressure.
// Samples become visible only at GPU completion; patching the next replay waits for the previous replay's fence.
inline CostResult cost_run(double hz,GuestLoad load,uint64_t steps=3600,uint64_t warmup=600) {
    if(!std::isfinite(hz) || hz<=0 || !steps)throw std::invalid_argument("invalid cost simulation");
    for(double v:{load.cost,load.real_spread,load.blend<0?load.cost:load.blend,load.blend_spike,load.busy,load.track,load.patch})
        if(!std::isfinite(v) || v<0)throw std::invalid_argument("invalid simulated cost");
    PacingDriver d;d.display(hz,PacingDriver::Source::reported);d.vblank(1/hz,1000);
    struct Sample {double ready=0,cost=0;bool blend=false,measured=false;};
    std::deque<Sample> samples;
    double gpu=1000,cpu=1000;uint64_t blends=0;CostResult out;PacingDriver::Counters before;
    const auto collect=[&](double now) {
        while(!samples.empty() && samples.front().ready<=now) {
            const auto s=samples.front();samples.pop_front();
            if(s.blend)d.blend_cost(s.cost);else {d.image_cost(s.cost);if(s.measured)++out.real_completed;}
        }
        if(gpu<=now)d.gpu_idle(now);
    };
    for(uint64_t frame=1;frame<=warmup+steps;++frame) {
        const double start=1000+double(frame-1)*PacingDriver::logic,now=std::max(start,cpu);
        collect(now);d.consume_cost(load.busy);d.patch_cost(load.patch);d.logic_frame(now,frame);
        const double real=load.real_cost();gpu=std::max(gpu,now)+real;samples.push_back({gpu,real,false,frame>warmup});d.real_submitted(now);
        if(frame>warmup)out.worst_real_delay=std::max(out.worst_real_delay,gpu-now);
        double at=now+load.track;collect(at);const auto plan=d.plan(at,true,true);uint32_t replays=0;
        for(uint32_t k=0;k<plan.count;++k) {
            auto slot=plan.slots[k];
            if(!d.admit(slot,at,replays>0))continue;
            if(slot.real)d.real_queued(slot);
            else {
                if(replays++){at=std::max(at,gpu)+load.patch;collect(at);if(!d.admit(slot,at,false))continue;}
                d.started(slot,at);const double cost=load.blend_cost(++blends);
                gpu=std::max(gpu,at)+cost;samples.push_back({gpu,cost,true});
            }
            const double shown=d.shown(slot.target,std::max(gpu,slot.target));
            d.presented(slot.target,shown);
            if(frame>warmup) {
                out.worst_lateness=std::max(out.worst_lateness,shown-slot.target);
                if(shown>slot.target+PacingDriver::late_seconds)++out.late;
            }
        }
        cpu=std::max(at,start+PacingDriver::logic)+load.busy;
        if(frame==warmup)before=d.counters();
    }
    collect(std::max(cpu,gpu));
    const auto c=d.counters();
    out.counters={c.blends-before.blends,c.reals-before.reals,c.skip_passed-before.skip_passed,c.skip_budget-before.skip_budget,
        c.real_dropped-before.real_dropped,c.late-before.late,c.reanchors-before.reanchors,c.slots-before.slots};
    out.images_per_second=double(out.counters.blends+out.counters.reals)/(double(steps)*PacingDriver::logic);out.margin=d.margin();
    return out;
}
struct RealResult {
    uint64_t presents=0,steps=0,on_target=0,dropped=0;
    double images_per_second=0,on_target_share=0,p50_motion_ms=0,p99_motion_ms=0,worst_lag=0,worst_gpu_stall=0,longest_gap=0;
};
// The render thread on a fake clock, Present by Present, as Device::time_images and flush_time do it.
class RealRun {
public:
    RealRun(PacingDriver& driver,Swapchain& swap,GuestLoad load):d_(driver),swap_(swap),load_(load) {d_.present_model(true);}
    // Runs `steps` logic steps and adds to the totals since the last reset().
    void run(uint64_t steps) {
        for(uint64_t i=0;i<steps;++i) {
            const double start=double(++step_)*logic_ms/1000,arrival=start+load_.work(step_);
            flush_until(std::max(arrival,free_));
            const double now=std::max(arrival,free_);
            out_.worst_lag=std::max(out_.worst_lag,now-arrival);
            d_.image_cost(load_.cost);d_.consume_cost(load_.busy);d_.patch_cost(load_.patch);d_.logic_frame(now,step_);
            d_.vblank(swap_.period(),swap_.last_tick(now));
            gpu_=std::max(gpu_,now)+load_.cost;
            out_.worst_gpu_stall=std::max(out_.worst_gpu_stall,gpu_-now-load_.cost);
            flush_until(now+load_.track);
            double at=now+load_.track;
            const auto plan=d_.plan(at,true,true);uint32_t blends=0;
            for(uint32_t k=0;k<plan.count;++k) {
                auto slot=plan.slots[k];
                flush_until(at);
                if(!d_.admit(slot,at,blends>0))continue;
                if(count_==images_.size()){d_.slot_lost();continue;}
                if(slot.real) {
                    d_.real_queued(slot);
                } else {
                    if(blends++){at=std::max(at,gpu_);flush_until(at);at+=load_.patch;}
                    d_.started(slot,at);
                    gpu_=std::max(gpu_,at)+load_.cost;
                }
                images_[count_++]={step_,slot.t,slot.target,d_.issue(slot.target)};
            }
            // The next update's batches: they fill the render thread once it starts, with Presents in between.
            const double next_start=double(step_+1)*logic_ms/1000;
            free_=std::max(at,next_start)+load_.busy;
            flush_until(free_);
            ++out_.steps;
        }
    }
    RealResult result() {
        RealResult r=out_;const double seconds=double(out_.steps)*logic_ms/1000;
        r.images_per_second=double(r.presents)/seconds;r.on_target_share=r.presents?double(r.on_target)/double(r.presents):0;
        if(!errors_.empty()) {
            const auto at=[&](double q){const size_t i=size_t(double(errors_.size()-1)*q);std::nth_element(errors_.begin(),errors_.begin()+ptrdiff_t(i),errors_.end());return errors_[i];};
            r.p50_motion_ms=at(0.5);r.p99_motion_ms=at(0.99);
        }
        return r;
    }
    void reset() {out_={};errors_.clear();}
private:
    struct Image {uint64_t step=0;double t=1,target=0,issue=0;};
    void flush_until(double until) {
        for(;sampled_<until;sampled_+=0.001)d_.composition(swap_.last_tick(sampled_),swap_.direct()); // Each batch has a look.
        for(;;) {
            if(!count_ || now_>until){now_=std::max(now_,until);return;}
            const auto& image=images_[0];
            now_=std::max(now_,image.issue);
            if(now_>until){now_=until;return;}
            const auto turn=image_turn(now_,image.issue,image.target,count_>1?images_[1].issue:-1);
            if(turn==ImageTurn::drop){pop();d_.slot_lost();++out_.dropped;continue;}
            if(!swap_.credit(now_) || swap_.flip_pending(now_,d_.flip_lag())){now_+=0.001;continue;} // Render thread polls once a millisecond.
            // The copy to the back buffer queues behind whatever the GPU is doing.
            const double copy=std::max({gpu_,now_,swap_.buffer_free()})+0.0003;
            gpu_=copy;
            const double flip=swap_.present(now_,copy);
            ++out_.presents;
            if(std::abs(flip-image.target)<swap_.period()/2)++out_.on_target;
            if(swap_.direct())d_.flip_late((flip-image.target)/swap_.period());
            errors_.push_back(std::abs(metrics_.present(flip,image.step,image.t).motion_error_ms));
            if(last_flip_>0)out_.longest_gap=std::max(out_.longest_gap,flip-last_flip_);
            last_flip_=flip;
            d_.presented(image.target,now_);
            pop();
        }
    }
    void pop() {for(uint32_t i=1;i<count_;++i)images_[i-1]=images_[i];--count_;}
    PacingDriver& d_;
    Swapchain& swap_;
    GuestLoad load_;
    PacingMetrics metrics_;
    std::array<Image,8> images_{};
    std::vector<double> errors_;
    RealResult out_;
    uint32_t count_=0;
    uint64_t step_=60000; // Far from zero: the swapchain's ticks and the guest's clock are unrelated.
    double now_=0,free_=0,gpu_=0,last_flip_=0,sampled_=double(step_)*logic_ms/1000;
};
}
