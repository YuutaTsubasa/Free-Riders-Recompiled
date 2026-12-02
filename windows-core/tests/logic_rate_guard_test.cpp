// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic_rate.h"
#include "logic_rate_guard.h"
#include <cassert>
#include <cstdio>
#include <string_view>

namespace core {
[[noreturn]] void unsupported(uint32_t pc,const char* message) {
    assert(pc==0x82370C94);
    throw std::runtime_error(message);
}
}
int main() {
    bool threw=false;
    try {core::logic_rate_guard(0x82370C94,"logic-rate boarding filter callback changed");}
    catch(const std::runtime_error& e) {threw=std::string_view(e.what())=="logic-rate boarding filter callback changed";}
    assert(threw);
    core::LogicRateEpoch epoch;
    const core::LogicRateObservation v{1,2,8,true,false,true};
    epoch.publish(v,3,false,{});const auto generation=epoch.generation;
    epoch.publish(v,4,false,{});
    assert(epoch.generation==generation+1 && epoch.selected==4 && epoch.steps==1);
    std::puts("logic_rate_guard_test: OFF guards throw; Retry starts a fresh epoch");
}
