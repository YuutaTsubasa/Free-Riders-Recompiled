// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string_view>

namespace core::live {
// TAIL1 recorder-side tail fixes; each bit can be turned off alone for A/B (CORE_LIVE_TAIL1).
enum Tail1 : uint32_t {tail1_presize=1,tail1_hash_adaptive=2,tail1_writer_edges=4,tail1_all=7};
inline uint32_t tail1_flags(std::string_view value) {
    if(value=="all")return tail1_all;
    if(value=="none" || value=="off")return 0;
    constexpr std::array names{"presize","hash_adaptive","writer_edges"};
    uint32_t flags=0;
    for(;;) {
        const auto comma=value.find(',');const auto name=value.substr(0,comma);
        const auto found=std::find(names.begin(),names.end(),name);
        if(found==names.end())throw std::runtime_error("CORE_LIVE_TAIL1 requires all, none, off, or presize,hash_adaptive,writer_edges");
        flags|=1u<<unsigned(found-names.begin());if(comma==value.npos)return flags;value.remove_prefix(comma+1);
    }
}
inline uint32_t tail1_flags() {
    static const auto flags=tail1_flags(std::getenv("CORE_LIVE_TAIL1")?std::getenv("CORE_LIVE_TAIL1"):"none");return flags;
}
// Diagnostic ranges for the periodic dirty copy (CORE_LIVE_TAIL1_TRACE=1); off in measurement runs.
inline bool tail1_trace() {
    static const bool trace=[] {
        const std::string_view value=std::getenv("CORE_LIVE_TAIL1_TRACE")?std::getenv("CORE_LIVE_TAIL1_TRACE"):"0";
        if(value!="0" && value!="1")throw std::runtime_error("CORE_LIVE_TAIL1_TRACE requires 0 or 1");
        return value=="1";
    }();return trace;
}
// T2: hash pages only while hashing pays. A window without one equal-page hit turns hashing off for the
// next window; the window after that probes again. Off only means "copy instead of skip".
struct HashPolicy {
    static constexpr uint64_t window=256;
    uint64_t start=0,hits=0;bool hashing=true,started=false;
    bool active(uint64_t frame) {
        if(!started){started=true;start=frame;}
        if(frame>=start+window) {
            // A probe window that found nothing turns hashing off; any other window ends in a probe.
            hashing=hashing?hits!=0:true;
            start=frame;hits=0;
        }
        return hashing;
    }
    void hit(){++hits;}
};
// T1: payload capacity class for a stream that must grow. A stream that already holds bytes grows straight to
// the largest recent burst instead of doubling once per push.
inline constexpr size_t burst_cap=16u<<20;   // largest class a burst jump may pick (race bursts are <= 8 MB)
inline constexpr unsigned small_spares=3;      // extra buffers prepared with a cold class below 1 MB
struct BurstHighWater {
    static constexpr uint64_t window=512;
    uint64_t start=0;size_t current=0,previous=0;
    size_t target(uint64_t epoch) {
        if(epoch>=start+window){previous=epoch>=start+2*window?0:current;current=0;start=epoch;}
        return std::max(current,previous);
    }
    void observe(uint64_t epoch,size_t size){target(epoch);current=std::max(current,size);}
};
}
