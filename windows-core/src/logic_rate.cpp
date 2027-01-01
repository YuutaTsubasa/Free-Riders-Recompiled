// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic_rate.h"
#include "runtime.h"
#include "race_observer.h"
#include "settings.h"
#include "diagnostics.h"
#include <chrono>
#include <mutex>

namespace core {
namespace {
std::mutex rate_mutex;
LogicRateEpoch epoch;
uint64_t completed_steps=0;
double game_seconds=0;
bool previous_advancing=false;
unsigned previous_rate=1;
auto started=std::chrono::steady_clock::now(),reported=started;
bool readable(uint64_t address,unsigned width) {
    return address && address+width<=GuestMemory::size && (width!=4 || !(address&3)) &&
        guest_thread->memory->is_committed(uint32_t(address),width);
}
LogicRateObservation observe() {
    LogicRateObservation v;
    if(!readable(0x83E52F8C,4))return v;
    v.object=uint32_t(load(0x83E52F8C,4));
    if(!v.object)return v;
    if(!readable(v.object,164))return v;
    v.controller=uint32_t(load(v.object+80,4));
    if(!readable(v.controller,2092))return v;
    v.phase=uint32_t(load(v.controller+8,4));
    const uint32_t kind=uint32_t(load(v.object+156,4)),variant=uint32_t(load(v.object+160,4));
    const uint32_t table=uint32_t(load(v.controller,4));
    const uint32_t expected=logic_rate_race_table(kind,variant);
    const uint32_t pause=uint32_t(load(v.controller+2088,4));
    if(pause) {
        if(!readable(uint64_t(pause)+123,1))return v;
        v.paused=load(pause+123,1)!=0;
    }
    v.supported=expected && table==expected && v.phase<=16 &&
        readable(uint64_t(v.controller)+2108,4) && load(v.controller+2108,4)==v.object;
    v.network=kind==4;
    if(v.supported && v.phase==8)
        v.ready=logic_rate_countdown_ready(v.object,v.controller,[](uint32_t address,unsigned width){return load(address,width);},readable);
    return v;
}
void publish_state() {
    if(!epoch.active && logic_rate()==1)return;
    publish_logic_rate_state(epoch.snapshot());
}
}
void logic_rate_constructed(uint32_t object) {
    std::lock_guard lock(rate_mutex);
#ifdef CORE_FUNC_CENSUS
    census::finish_race();
#endif
    epoch.constructed(object);publish_state();
    logic_skipped_draws.store(0);completed_steps=0;game_seconds=0;previous_advancing=false;previous_rate=1;
    started=reported=std::chrono::steady_clock::now();
}
void logic_rate_clock(uint32_t clock) {
    if(clock!=0x83E53810)return;
    race_step_completed();
    const unsigned requested=requested_logic_rate();
    std::lock_guard lock(rate_mutex);
    const auto v=observe();
    if(previous_advancing) {++completed_steps;game_seconds+=1.0/(60*previous_rate);}
    const bool latched=epoch.latched;
    const auto generation=epoch.generation;
    const std::array<uint32_t,3> counters={uint32_t(load(clock+56,4)),uint32_t(load(clock+68,4)),uint32_t(load(clock+76,4))};
    epoch.publish(v,requested,network_session_seen.load(std::memory_order_relaxed),counters);
#ifdef CORE_FUNC_CENSUS
    if(epoch.generation!=generation || epoch.ended || !v.object)census::finish_race();
    const bool count=epoch.advancing && (v.phase==10 || v.phase==11);
    census::Race race;
    if(count)race={v.object,uint32_t(load(v.object+128,4)),uint32_t(load(v.object+156,4)),
        uint32_t(load(v.object+160,4)),uint32_t(load(v.controller+12,4)),epoch.selected};
    census::step(race,count);
#endif
    publish_state();
    const unsigned rate=logic_rate();
    apply_logic_step(rate,[&](unsigned offset,unsigned width){return load(clock+offset,width);},
        [&](unsigned offset,uint32_t value,unsigned width){store(clock+offset,value,width);});
    if(epoch.latched && (!latched || generation!=epoch.generation)) {
        started=reported=std::chrono::steady_clock::now();completed_steps=0;logic_skipped_draws.store(0);game_seconds=0;
        diagnostic_log("LIVE logic_rate requested=%u used=%u reason=%s object=0x%08X controller=0x%08X\n",
            requested,epoch.selected,epoch.reason,epoch.object,epoch.controller);
    }
    previous_advancing=epoch.latched && (v.phase==10 || v.phase==11 || (v.phase==8 && v.ready)) && !v.paused;
    previous_rate=rate;
    const auto now=std::chrono::steady_clock::now();
    if(previous_advancing && now-reported>=std::chrono::seconds(1)) {
        diagnostic_log("LIVE logic_time rate=%u game_s=%.9f wall_s=%.9f steps=%llu skipped_draws=%llu phase=%u\n",
            rate,game_seconds,std::chrono::duration<double>(now-started).count(),completed_steps,logic_skipped_draws.load(),v.phase);
        reported=now;
    }
}
}
