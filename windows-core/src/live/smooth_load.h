// SPDX-License-Identifier: GPL-3.0-or-later
// B10 SMOOTH-LOAD: what reaches the screen while things are still loading, and which CPUs background work may use
// while frames are being animated. Pure logic plus thin Windows queries, so the rules are unit-testable.
#pragma once
#include "l4b.h"
#include <Windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace core::live {
// ---------------------------------------------------------------- 1. never present a partial frame outside races
inline bool hold_partial_enabled(std::string_view value) {
    if(value=="on")return true;
    if(value=="off")return false;
    throw std::runtime_error("CORE_LIVE_HOLD_PARTIAL requires on or off");
}
inline bool hold_partial_config() {
    const auto* value=std::getenv("CORE_LIVE_HOLD_PARTIAL");return hold_partial_enabled(value?value:"on");
}
// Fail-open limit of one run of partial frames: a stuck compile must not look like a hung game. 0 = no limit.
inline uint32_t hold_limit_config() {
    const auto value=pso_env("CORE_LIVE_HOLD_MAX_MS","10000");
    return value.empty()?0:pso_number(value,"CORE_LIVE_HOLD_MAX_MS",600000);
}
enum class HoldShow:uint8_t {frame,last_complete,boot_image};
struct HoldDecision {
    HoldShow show=HoldShow::frame;
    bool keep=false;    // this frame becomes the image to repeat
    bool expired=false; // the limit ended the hold: a partial frame is shown
};
// Decides, for each real frame, what reaches the output. `active` = outside races (races keep today's behaviour and
// pay no copy). `skipped` = draws/blits left out because a PSO or shader was not ready. Frames before the first one
// that drew anything have nothing to repeat and never show black: the boot image stays up.
class PresentHold {
    bool have_image_=false;
    double since_=-1;
public:
    bool have_image() const {return have_image_;}
    HoldDecision decide(bool active,uint64_t skipped,uint64_t draws,double now_ms,double limit_ms) {
        if(!active){since_=-1;return {};}
        if(skipped) {
            if(since_<0)since_=now_ms;
            if(limit_ms>0 && now_ms-since_>=limit_ms)return {HoldShow::frame,false,true};
            return {have_image_?HoldShow::last_complete:HoldShow::boot_image,false,false};
        }
        since_=-1;
        if(!draws && !have_image_)return {HoldShow::boot_image,false,false};
        have_image_=true;
        return {HoldShow::frame,true,false};
    }
};
// Frame-log column present_held.
inline uint64_t present_held_value(HoldShow show) {return show==HoldShow::last_complete?1:show==HoldShow::boot_image?2:0;}
// Shutdown counters over the frame log, in frame order.
struct HoldTotals {
    uint64_t held=0,boot=0,runs=0,longest=0,run=0;
    void add(uint64_t present_held) {
        if(!present_held){run=0;return;}
        if(present_held==2)++boot;else ++held;
        if(!run++)++runs;
        longest=(std::max)(longest,run);
    }
};
// ---------------------------------------------------------------- 2. background work during animation
// Lanes allowed while frames are animated: the game and render threads keep their physical cores.
inline uint32_t anim_lane_cap(uint32_t physical_cores) {return physical_cores>3?physical_cores-2:1;}
struct LogicalCpu {ULONG id;uint32_t core,index;}; // CPU Set id, physical core, logical processor number
struct AnimCpus {std::vector<ULONG> lanes,decode;};
// Reserves the first `reserved` physical cores (host_processor_mask: game = 0, render = 1). Compile lanes get one
// logical processor on each of the last `lanes` cores, so no two running lanes share a core. Texture decode workers
// (the render thread waits for them) get the sibling logical processors of those cores, so they never queue behind a
// lane at equal priority; without SMT they share the lanes' processors. Too few cores for the request: no placement.
inline AnimCpus anim_cpu_plan(std::span<const LogicalCpu> cpus,uint32_t lanes,uint32_t reserved=2) {
    std::map<uint32_t,std::vector<LogicalCpu>> cores;
    for(const auto& cpu:cpus)cores[cpu.core].push_back(cpu);
    AnimCpus out;
    if(!lanes || cores.size()<size_t(lanes)+reserved)return out;
    auto core=cores.begin();std::advance(core,ptrdiff_t(cores.size()-lanes));
    for(;core!=cores.end();++core) {
        auto& logical=core->second;
        std::sort(logical.begin(),logical.end(),[](const LogicalCpu& a,const LogicalCpu& b){return a.index<b.index;});
        out.lanes.push_back(logical.front().id);
        for(size_t i=1;i<logical.size();++i)out.decode.push_back(logical[i].id);
    }
    if(out.decode.empty())out.decode=out.lanes;
    return out;
}
inline std::vector<LogicalCpu> system_cpus() {
    ULONG bytes=0;GetSystemCpuSetInformation(nullptr,0,&bytes,GetCurrentProcess(),0);
    if(!bytes)return {};
    std::vector<std::byte> buffer(bytes);
    auto* first=reinterpret_cast<SYSTEM_CPU_SET_INFORMATION*>(buffer.data());
    if(!GetSystemCpuSetInformation(first,bytes,&bytes,GetCurrentProcess(),0))return {};
    DWORD_PTR allowed=0,system=0;
    if(!GetProcessAffinityMask(GetCurrentProcess(),&allowed,&system))return {};
    std::vector<LogicalCpu> out;
    for(size_t at=0;at<bytes;) {
        const auto* entry=reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION*>(buffer.data()+at);
        if(!entry->Size)break;
        if(entry->Type==CpuSetInformation) {
            const auto& set=entry->CpuSet;
            if(!set.Group && set.LogicalProcessorIndex<sizeof(DWORD_PTR)*8 && ((allowed>>set.LogicalProcessorIndex)&1))
                out.push_back({set.Id,set.CoreIndex,set.LogicalProcessorIndex});
        }
        at+=entry->Size;
    }
    return out;
}
inline uint32_t physical_cores(std::span<const LogicalCpu> cpus) {
    std::map<uint32_t,bool> cores;for(const auto& cpu:cpus)cores[cpu.core]=true;
    if(!cores.empty())return uint32_t(cores.size());
    const auto logical=std::thread::hardware_concurrency();return logical?logical:1;
}
struct AnimPolicy {
    uint32_t lanes=0; // 0 = old behaviour (loading raises every lane, no cap, no placement)
    uint32_t physical=1;
    AnimCpus cpus;
};
// CORE_LIVE_PSO_ANIM_LANES=<n> (default physical cores - 2; 0 = old behaviour),
// CORE_LIVE_PSO_ANIM_CPUSETS=on|off (default on; off keeps the cap and priorities but places nothing).
inline AnimPolicy anim_policy() {
    AnimPolicy policy;
    const auto cpus=system_cpus();
    policy.physical=physical_cores(cpus);
    const auto fallback=std::to_string(anim_lane_cap(policy.physical));
    const auto lanes=pso_env("CORE_LIVE_PSO_ANIM_LANES",fallback);
    policy.lanes=lanes.empty()?0:pso_number(lanes,"CORE_LIVE_PSO_ANIM_LANES",64);
    const auto* sets=std::getenv("CORE_LIVE_PSO_ANIM_CPUSETS");
    const std::string_view placement=sets?sets:"on";
    if(placement!="on" && placement!="off")throw std::runtime_error("CORE_LIVE_PSO_ANIM_CPUSETS requires on or off");
    if(policy.lanes && placement=="on")policy.cpus=anim_cpu_plan(cpus,policy.lanes);
    return policy;
}
// Empty clears the selection (the thread may run anywhere). A refusal only loses the placement.
inline void select_cpus(HANDLE thread,std::span<const ULONG> ids) {
    SetThreadSelectedCpuSets(thread,ids.empty()?nullptr:ids.data(),ULONG(ids.size()));
}
}
