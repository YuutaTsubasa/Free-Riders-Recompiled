// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "logic_rate_guest.h"
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string_view>

namespace core {
inline unsigned parse_logic_rate(std::string_view value) {
    if(value=="1")return 1;
    if(value=="2")return 2;
    if(value=="3")return 3;
    if(value=="4")return 4;
    throw std::runtime_error("CORE_LOGIC_RATE requires 1, 2, 3 or 4");
}
// Development option: environment only, so neither the launcher nor settings.ini can select it. Default 1.
inline unsigned requested_logic_rate() {
    static const unsigned rate=[] {
        const char* value=std::getenv("CORE_LOGIC_RATE");
        return parse_logic_rate(value && *value ? value : "1");
    }();
    return rate;
}
inline void validate_logic_rate_configuration(unsigned requested,bool completion,bool telemetry) {
    if(!completion && (requested>1 || telemetry))
        throw std::runtime_error("CORE_SCHED_COMPLETION=1 is required for increased logic rate or CORE_LOGIC_TELEMETRY");
}
inline std::atomic<bool> network_session_seen{false};
inline std::atomic<uint64_t> logic_skipped_draws{0};
inline bool logic_session_import(std::string_view name) {return name.starts_with("__imp__XamSession");}
inline void logic_rate_session_attempt() {
    network_session_seen.store(true,std::memory_order_relaxed);
    if(logic_rate()>1)throw std::runtime_error("network session requires a new x1 race");
}
struct LogicRateObservation {
    uint32_t object{},controller{},phase{};
    bool supported{},paused{},ready{},network{};
};
inline constexpr uint32_t logic_rate_race_table(uint32_t kind,uint32_t variant) {
    switch(kind) {
    case 0:return variant?0x8219EB78u:0x8219ECF0u;
    case 1:return 0x8219EB78u;
    case 2:return 0x8219EC60u;
    case 3:return 0x8219FAA0u;
    case 4:return 0x8219EBE8u;
    default:return 0;
    }
}
template<class Read,class Readable> bool logic_rate_countdown_ready(uint32_t object,uint32_t controller,Read read,Readable readable) {
    if(read(object+160,4))return true;
    if(!readable(uint64_t(controller)+2192,4))return false;
    const uint32_t owner=uint32_t(read(controller+2192,4));
    if(!owner)return true;
    if(!readable(owner,32))return false;
    const uint32_t table=uint32_t(read(owner,4));
    if(!readable(uint64_t(table)+24,4) || read(table+24,4)!=0x8224F868)return false;
    if(!readable(0x83E52FDC,4))return false;
    const uint32_t manager=uint32_t(read(0x83E52FDC,4));
    if(!readable(manager,44))return false;
    const uint32_t count=uint32_t(read(manager+20,4));
    const uint32_t begin=uint32_t(read(manager+36,4)),end=uint32_t(read(manager+40,4));
    if(!count || count>16 || !begin || (begin&3) || end<=begin || (end-begin)%4 ||
        (end-begin)/4>count || !readable(begin,4))return false;
    const uint32_t rider=uint32_t(read(begin,4));
    return rider && !(rider&3) && readable(rider,4);
}
struct LogicRateEpoch {
    uint32_t object{},controller{};
    unsigned selected=1;
    bool latched=false,active=false,aligned=true,advancing=false,ended=false;
    uint64_t steps=0;
    const char* reason="outside_race";
    std::array<uint32_t,3> source{},value{},remainder{};
    std::array<uint32_t,3> ordinal_value{};
    uint64_t ordinal_late68=0;
    uint64_t generation=0;
    void constructed(uint32_t next) {const auto next_generation=generation+1;*this={};object=next;generation=next_generation;}
    void publish(const LogicRateObservation& v,unsigned requested,bool network,const std::array<uint32_t,3>& counters) {
        if(v.object!=object)constructed(v.object);
        if(ended && v.phase<=11)constructed(v.object);
        // Retry reuses the race object, including when the previous race never reached results.
        if(active && v.phase<10)constructed(v.object);
        const bool running=v.phase==10 || v.phase==11;
        const bool entering=v.phase==8 && v.ready;
        network=network || v.network;
        if(!latched && (entering || running)) {
            controller=v.controller;latched=true;
            selected=requested;
            reason=requested==1?"requested":network?"network_session":!v.supported?"unknown_race":!entering?"late_attachment":"race_start";
            if(network || !v.supported || !entering)selected=1;
            source=value=counters;remainder={};
        }
        if(latched && selected>1 && (entering || running) && (!v.supported || v.controller!=controller))
            throw std::runtime_error("logic-rate race identity changed before teardown");
        const bool was_active=active;
        active=latched && (entering || running) && selected>1;
        if(active) {
            for(unsigned i=0;i<source.size();++i) {
                if(was_active) {
                    const uint64_t delta=uint64_t(uint32_t(counters[i]-source[i]))+remainder[i];
                    value[i]+=uint32_t(delta/selected);remainder[i]=uint32_t(delta%selected);
                }
                // A pending gameplay group keeps its ordinal across pause; the next group catches up.
                if(!was_active || steps%selected==0) {
                    ordinal_value[i]=value[i];if(i==1)ordinal_late68=0;
                } else if(i==1 && advancing) {
                    // +68 is written after publication; this delta closes the previous active substep.
                    ordinal_late68+=uint32_t(counters[i]-source[i]);
                }
                source[i]=counters[i];
            }
        }
        aligned=!active || (!v.paused && (steps+1)%selected==0);
        advancing=active && !v.paused;
        if(advancing)++steps;
        if(latched && v.phase>11)ended=true;
    }
    LogicRateSnapshot snapshot() const noexcept {
        return {active?selected:1,aligned,source,value,remainder,ordinal_value,ordinal_late68};
    }
};
template<class Read,class Write> void apply_logic_step(unsigned rate,Read read,Write write) {
    if(rate==1)return;
    if(read(0,4)!=0x821AAA50 || read(4,4)!=0x3F800000 || read(12,4)!=0x42700000 ||
        read(16,4)!=0x3C888889 || read(20,4)!=0x3F800000 || read(40,4)!=0x3F800000)
        throw std::runtime_error("logic rate requires the verified fixed game clock");
    const float frames=1.0f/float(rate),seconds=(1.0f/60.0f)*frames;
    write(32,std::bit_cast<uint32_t>(seconds*1000.0f),4);
    write(36,std::bit_cast<uint32_t>(seconds),4);
    write(40,std::bit_cast<uint32_t>(frames),4);
    write(91,0,1);
}
void logic_rate_constructed(uint32_t object);
void logic_rate_clock(uint32_t clock);
inline void logic_rate_present(bool skipped) {if(skipped)logic_skipped_draws.fetch_add(1,std::memory_order_relaxed);}
}
