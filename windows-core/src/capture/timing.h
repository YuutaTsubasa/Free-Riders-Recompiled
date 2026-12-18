// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#if CORE_CAPTURE_MODE >= 2
#include <chrono>

namespace core::capture {
struct StageTimer {
    using Clock=std::chrono::steady_clock;
    double& total;
    inline static thread_local StageTimer* active=nullptr;
    StageTimer* parent=active;
    Clock::time_point start=Clock::now();
    const Clock::time_point begin=start;
    double* wall=nullptr;
    double* all_wall=nullptr;
    static double ms(Clock::duration d) {return std::chrono::duration<double,std::milli>(d).count();}
    explicit StageTimer(double& total,double* wall=nullptr,double* all_wall=nullptr):total(total),wall(wall),all_wall(all_wall) {
        if(parent)parent->total+=ms(start-parent->start);
        active=this;
    }
    ~StageTimer() {
        const auto end=Clock::now();total+=ms(end-start);active=parent;
        if(wall)*wall+=ms(end-begin);
        if(all_wall)*all_wall+=ms(end-begin);
        if(parent)parent->start=end;
    }
};
}
#endif
