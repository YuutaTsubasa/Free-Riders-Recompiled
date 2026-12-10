// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// From knuckleslee's windows-core/src/live/pacing_policy.h (PR #467); only the namespace and include paths changed.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace sfr::pacing {
class RefreshEstimator {
public:
    static constexpr size_t window=96,clusters=8;
    explicit RefreshEstimator(double reported_hz=0) {
        if(!std::isfinite(reported_hz) || reported_hz<0)throw std::invalid_argument("invalid refresh seed");
        if(reported_hz>0)period_=1/reported_hz;
        if(!std::isfinite(period_))throw std::invalid_argument("invalid refresh seed");
    }
    void observe(double seconds) {
        if(!std::isfinite(seconds) || seconds<=0 || seconds>1)return; // Long stalls are not refresh samples.
        auto& old=samples_[next_];
        if(old.generation==groups_[old.group].generation && old.seconds>0) {
            auto& g=groups_[old.group];g.sum-=old.seconds;--g.count;
        }
        size_t slot=clusters;
        for(size_t i=0;i<clusters;++i)if(groups_[i].count && std::abs(seconds/mean(groups_[i])-1)<0.005){slot=i;break;}
        if(slot==clusters) {
            slot=0;
            for(size_t i=1;i<clusters;++i)if(groups_[i].count<groups_[slot].count)slot=i;
            auto& g=groups_[slot];g.sum=0;g.count=0;++g.generation;
        }
        auto& g=groups_[slot];g.sum+=seconds;++g.count;
        old={seconds,slot,g.generation};next_=(next_+1)%window;count_=std::min(count_+1,window);
        // Eight bounded clusters keep insertion, eviction and classification O(1), including after a rate change.
        double shortest=0;
        for(const auto& c:groups_)if(c.count>=3 && (!shortest || mean(c)<shortest))shortest=mean(c);
        if(shortest>0)period_=shortest;
        size_t conforming=0,singles=0;
        for(const auto& c:groups_)if(c.count) {
            const double ratio=mean(c)/period_,multiple=std::round(ratio);
            if(multiple>=1 && multiple<=8 && std::abs(ratio-multiple)<0.01) {
                conforming+=c.count;if(multiple==1)singles+=c.count;
            }
        }
        confident_=count_>=24 && singles>=4 && double(conforming)>=double(count_)*0.85;
        variable_=count_>=32 && double(conforming)<double(count_)*0.85;
    }
    double period() const {return period_;}
    bool confident() const {return confident_;}
    bool variable() const {return variable_;}
private:
    struct Group {double sum=0;size_t count=0;uint64_t generation=0;};
    struct Sample {double seconds=0;size_t group=0;uint64_t generation=0;};
    static double mean(const Group& g) {return g.sum/double(g.count);}
    std::array<Group,clusters> groups_{};
    std::array<Sample,window> samples_{};
    size_t next_=0,count_=0;
    double period_=1.0/60;
    bool confident_=false,variable_=false;
};

class RecentCosts {
public:
    static constexpr size_t window=32;
    template<class Iterator> static std::array<double,2> percentiles(Iterator begin,Iterator end) {
        const auto count=end-begin;if(!count)return {};
        std::sort(begin,end);
        return {begin[(count-1)/2],begin[(9*count+9)/10-1]};
    }
    void add(double seconds) {
        if(!std::isfinite(seconds) || seconds<0)throw std::invalid_argument("invalid image cost");
        values_[next_]=seconds;next_=(next_+1)%window;count_=std::min(count_+1,window);
        auto sorted=values_;const auto p=percentiles(sorted.begin(),sorted.begin()+count_);
        p50_=p[0];p90_=p[1];
    }
    double p50() const {return p50_;}
    double p90() const {return p90_;}
    bool empty() const {return count_==0;}
private:
    std::array<double,window> values_{};
    size_t next_=0,count_=0;
    double p50_=0,p90_=0;
};

class TimePolicy {
public:
    static constexpr double logic_seconds=1.0/60,min_margin_seconds=0.002,finish_seconds=0.001,margin_up=0.0001,margin_down=0.00002;
    static constexpr size_t cost_window=RecentCosts::window;
    static constexpr double real_only_ratio=0.98; // Up to about 61 Hz every refresh can show a real image.
    // A supplied VRR range is active, even when our own uniform cadence looks fixed to the estimator.
    explicit TimePolicy(double reported_hz=0,double min_hz=0,double max_hz=0) {display(reported_hz,min_hz,max_hz);}
    // A runtime display change keeps the measured costs: the GPU did not change with the monitor.
    void display(double reported_hz,double min_hz=0,double max_hz=0) {
        if(!std::isfinite(min_hz) || !std::isfinite(max_hz) || min_hz<0 || max_hz<min_hz ||
            (min_hz==0 && max_hz!=0) || (min_hz>0 && !std::isfinite(1/min_hz)))
            throw std::invalid_argument("invalid policy refresh range");
        refresh_=RefreshEstimator(reported_hz);min_hz_=min_hz;max_hz_=max_hz;reported_=reported_hz>0;
    }
    static double ratio(double expected_seconds,double older_seconds,double latency) {
        return std::clamp((expected_seconds-latency-older_seconds)*60,0.0,1.0);
    }
    // Deliberately skipped refreshes cannot override a known physical display rate.
    void present_interval(double seconds) {if(!reported_)refresh_.observe(seconds);}
    // For a display nothing else describes: real images still show every refresh their cadence touches.
    void observe_refresh(double seconds) {refresh_.observe(seconds);}
    // What a slot right after the frame's arrival needs: the real image, the first blend (patched by the tracking worker
    // meanwhile) and finishing up.
    double margin_needed() const {return cost()+blend_cost()+finish_seconds;}
    // How far a logic frame usually arrives behind the smoothed clock: a logic update's own length varies by milliseconds.
    void arrival_late(double seconds) {if(std::isfinite(seconds) && seconds>=0)late_=seconds;}
    double arrival_late() const {return late_;}
    // Display time D shows logic time D-latency(): the newest frame is one step away, plus this margin to make its images.
    double margin() const {return margin_;}
    double latency() const {return logic_seconds+margin_;}
    void image_cost(double seconds) {costs_.add(seconds);}
    void blend_cost(double seconds) {blends_.add(seconds);}
    void forget_blend_cost() {blends_=RecentCosts{};}
    double blend_cost() const {return blends_.empty()?cost():blends_.p90();}
    double blend_p50() const {return blends_.p50();}
    double blend_p90() const {return blends_.p90();}
    double real_p50() const {return costs_.p50();}
    void logic_frame() {
        // t follows the margin: it may only ever creep, even when the cost estimate changes.
        margin_+=std::clamp(std::clamp(margin_needed()+late_,min_margin_seconds,logic_seconds)-margin_,-margin_down,margin_up);
    }
    double expected(double now,double last_present) const {
        const double interval=period(),earliest=now+cost();
        const double ticks=std::max(1.0,std::ceil((earliest-last_present)/interval-1e-9));
        return last_present+ticks*interval;
    }
    struct RealImage {uint64_t step=0;double expected=0;};
    // Without blends nothing is shown late on purpose: the newest finished image at the next free refresh.
    RealImage real_image(double now,double last_present,uint64_t /*next_step*/,uint64_t newest_step) const {
        const double interval=period_floor();
        return {newest_step,min_hz_>0?std::max(now,last_present+interval):
            last_present+std::max(1.0,std::ceil((now-last_present)/interval-1e-9))*interval};
    }
    double period() const {return period_floor();}
    double cost() const {return costs_.p90();}
    bool real_only() const {return period_floor()>=real_only_ratio*logic_seconds;}
    bool real_over_budget() const {return cost()>logic_seconds;}
    bool is_vrr() const {return min_hz_>0;}
    const RefreshEstimator& refresh() const {return refresh_;}
private:
    double period_floor() const {return min_hz_>0?1/max_hz_:refresh_.period();}
    RefreshEstimator refresh_;
    RecentCosts costs_,blends_;
    double min_hz_=0,max_hz_=0,late_=0,margin_=min_margin_seconds;
    bool reported_=false;
};
}
