// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// From knuckleslee's windows-core/src/live/pacing_metrics.h (PR #467); only the namespace and include paths changed.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace sfr::pacing {
class PacingMetrics {
public:
    static constexpr size_t window=240;
    struct Image {double seconds=0;uint64_t step=0;double t=1;};
    struct Values {
        double present_interval_ms=0,present_jitter_ms=0,motion_error_ms=0;
        void include(const Values& v) {
            present_interval_ms=std::max(present_interval_ms,std::abs(v.present_interval_ms));
            present_jitter_ms=std::max(present_jitter_ms,std::abs(v.present_jitter_ms));
            motion_error_ms=std::max(motion_error_ms,std::abs(v.motion_error_ms));
        }
    };
    struct Judder {
        uint64_t intervals=0,empty_intervals=0;
        double longest_gap_ms=0;
        double empty_percent() const {return intervals?100.0*double(empty_intervals)/double(intervals):0;}
        // Fixed refresh uses its period; VRR uses its maximum hold interval (the refresh floor).
        void gap(double seconds,double period,bool new_image) {
            const auto ticks=uint64_t(new_image?std::max(1.0,std::ceil(seconds/period-1e-7)):std::max(0.0,std::floor(seconds/period+1e-7)));
            intervals+=ticks;empty_intervals+=ticks-(new_image && ticks?1:0);
            longest_gap_ms=std::max(longest_gap_ms,seconds*1000);
        }
    };
    // step is the newer logic state: shown time is (step-1+t)/60. Both windows include this image.
    Values present(double seconds,uint64_t step,double t) {
        const Image image{seconds,step,t};Values v;
        if(count_) {
            const auto& last=images_[(next_+window-1)%window];
            const double dx=seconds-last.seconds,dy=logic_delta(image,last);
            v.present_interval_ms=dx*1000;
            interval_sum_-=intervals_[interval_next_];intervals_[interval_next_]=dx;interval_sum_+=dx;
            interval_next_=(interval_next_+1)%window;interval_count_=std::min(interval_count_+1,window);
            v.present_jitter_ms=std::abs(dx-interval_sum_/double(interval_count_))*1000;
            // Move the fit's origin to this image; sums stay small even after hours of QPC uptime.
            sxx_+=double(count_)*dx*dx-2*dx*sx_;
            sxy_+=double(count_)*dx*dy-dx*sy_-dy*sx_;
            sx_-=double(count_)*dx;sy_-=double(count_)*dy;
        }
        if(count_==window) {
            const auto& old=images_[next_];const double x=old.seconds-seconds,y=logic_delta(old,image);
            sx_-=x;sy_-=y;sxx_-=x*x;sxy_-=x*y;
        } else ++count_;
        images_[next_]=image;next_=(next_+1)%window;
        const double n=double(count_),xx=sxx_-sx_*sx_/n,xy=sxy_-sx_*sy_/n;
        if(count_>1 && xx>0)v.motion_error_ms=(xy/xx*sx_-sy_)/n*1000;
        return v;
    }
private:
    static double logic_delta(const Image& a,const Image& b) {
        const double steps=a.step>=b.step?double(a.step-b.step):-double(b.step-a.step);
        return (steps+a.t-b.t)/60;
    }
    std::array<Image,window> images_{};
    std::array<double,window> intervals_{};
    size_t next_=0,count_=0,interval_next_=0,interval_count_=0;
    double interval_sum_=0,sx_=0,sy_=0,sxx_=0,sxy_=0;
};
struct PacingFrame {uint64_t frame=0;PacingMetrics::Values values;};
}
