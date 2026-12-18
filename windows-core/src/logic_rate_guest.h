// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Included by generated guest code, after runtime.h has defined its helper macros such as zero().
// Keep this free of settings.h, which brings in Windows.h and <chrono>.
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <immintrin.h>
#include <type_traits>
#include "logic_rate_guard.h"

namespace core {
inline std::atomic<unsigned> active_logic_rate{1};
inline std::atomic<bool> active_logic_aligned{true};
inline std::array<std::atomic<uint32_t>,3> logic_counter_source{},logic_counter_value{},logic_counter_remainder{};
inline std::array<std::atomic<uint32_t>,3> logic_ordinal_value{};
inline std::atomic<uint64_t> logic_ordinal_late68{0};
inline std::atomic<uint64_t> logic_publication{0};
struct LogicRateSnapshot {
    unsigned rate=1;
    bool aligned=true;
    std::array<uint32_t,3> source{},value{},remainder{},ordinal_value{};
    uint64_t ordinal_late68=0;
    uint32_t counter(uint32_t offset,uint32_t raw) const noexcept {
        if(rate==1)return raw;
        const unsigned i=offset==56?0:offset==68?1:2;
        return value[i]+uint32_t((uint64_t(uint32_t(raw-source[i]))+remainder[i])/rate);
    }
    uint32_t playback_counter(uint32_t raw) const noexcept {
        return counter(76,raw);
    }
    uint32_t ordinal(uint32_t offset,uint32_t raw) const noexcept {
        if(rate==1)return raw;
        const unsigned i=offset==56?0:offset==68?1:2;
        // Retain observed +68 advances from this group, including ones followed by a frozen step.
        const uint64_t late=uint64_t(uint32_t(raw-source[i]))+(i==1?ordinal_late68:0);
        return ordinal_value[i]+uint32_t((late+rate-1)/rate);
    }
    uint32_t ordinal(uint32_t offset) const noexcept {
        return ordinal_value[offset==56?0:offset==68?1:2];
    }
    bool playback_step() const noexcept {return rate==1 || remainder[2]+1==rate;}
};
struct LogicRateFlags {unsigned rate=1;bool aligned=true;};
template<unsigned Fields> using LogicRateRead = std::conditional_t<(Fields<=1),LogicRateFlags,LogicRateSnapshot>;
inline void logic_rate_retry(unsigned& backoff,uint64_t version) noexcept {
    for(unsigned i=0;i<backoff;++i)_mm_pause();
    if(backoff<64)backoff*=2;
    else if(version&1)logic_publication.wait(version);
}
// Mask: alignment, counter56/68/76, ordinal56/68/76, playback cadence.
template<unsigned Fields> __declspec(noinline) inline LogicRateRead<Fields> logic_rate_snapshot_x2() noexcept {
    LogicRateRead<Fields> state;
    unsigned backoff=1;
    for(;;) {
        const uint64_t before=logic_publication.load();
        if(before&1) {logic_rate_retry(backoff,before);continue;}
        state.rate=active_logic_rate.load();
        if(state.rate==1)return {};
        if constexpr(Fields&1)state.aligned=active_logic_aligned.load();
        if constexpr(Fields>1) {
            for(unsigned i=0;i<3;++i) {
                if((Fields&(2u<<i)) || (i==1 && (Fields&32)))
                    state.source[i]=logic_counter_source[i].load();
                if(Fields&(2u<<i))state.value[i]=logic_counter_value[i].load();
                if((Fields&(2u<<i)) || (i==2 && (Fields&128)))
                    state.remainder[i]=logic_counter_remainder[i].load();
                if(Fields&(16u<<i))state.ordinal_value[i]=logic_ordinal_value[i].load();
            }
            if constexpr(Fields&32)state.ordinal_late68=logic_ordinal_late68.load();
        }
        if(before==logic_publication.load())return state;
        logic_rate_retry(backoff,before);
    }
}
template<unsigned Fields=255> __forceinline LogicRateRead<Fields> logic_rate_snapshot() noexcept {
    // An x1 reader needs no tuple, version check, or out-of-line snapshot call.
    const unsigned rate=active_logic_rate.load();
    if constexpr(Fields==0) {LogicRateFlags state;state.rate=rate;return state;}
    if(rate==1)return {};
    return logic_rate_snapshot_x2<Fields>();
}
// Writers are serialized by rate_mutex; sequentially consistent fields make retries race-free.
inline void publish_logic_rate_state(const LogicRateSnapshot& state) noexcept {
    if(state.rate==1 && active_logic_rate.load()==1)return;
    logic_publication.fetch_add(1);
    for(unsigned i=0;i<3;++i) {
        logic_counter_source[i].store(state.source[i]);
        logic_counter_value[i].store(state.value[i]);
        logic_counter_remainder[i].store(state.remainder[i]);
        logic_ordinal_value[i].store(state.ordinal_value[i]);
    }
    logic_ordinal_late68.store(state.ordinal_late68);
    active_logic_aligned.store(state.aligned);
    active_logic_rate.store(state.rate);
    logic_publication.fetch_add(1);
    logic_publication.notify_all();
}
inline unsigned logic_rate() noexcept {return active_logic_rate.load(std::memory_order_relaxed);}
inline bool logic_rate_aligned() noexcept {return active_logic_aligned.load(std::memory_order_relaxed);}
inline uint32_t logic_rate_counter(uint32_t offset,uint32_t value) noexcept {
    return logic_rate_snapshot().counter(offset,value);
}
constexpr uint32_t logic_rate_interval(uint32_t ticks, unsigned rate) noexcept {
    return ticks && ticks < rate ? 1 : ticks / rate;
}
inline double logic_rate_boarding_alpha(double remaining, unsigned rate) noexcept {
    const double step=1.0/rate;
    const double denominator=remaining-1.0+step;
    return double(float(step/(denominator>step?denominator:step)));
}
inline double logic_rate_lerp_alpha(double alpha, unsigned rate) noexcept {
    if (!(alpha<1.0)) return alpha;  // 1 stays 1; above 1 (an overshooting gain) has no per-step root
    return double(float(1.0-std::pow(1.0-alpha,1.0/rate)));
}
inline double logic_rate_frame_timer(double previous, double result, int direction, unsigned rate) noexcept {
    // Reconstruct authored frame ticks; repeated binary32 thirds otherwise miss exact compare boundaries.
    // shortcut: off-grid/large timers keep native rounding; use owner-specific carry if their boundaries need correction.
    const double ticks=std::round(previous*rate);
    if(rate>2 && result==double(float(previous+direction*double(1.0f/rate))) &&
       std::isfinite(ticks) && std::abs(ticks)<0x1p23 &&
       double(float(ticks/rate))==previous)
        return double(float((ticks+direction)/rate));
    return result;
}
inline bool logic_rate_playback_step() noexcept {
    // Clock +76 continues during pause, unlike gameplay alignment.
    return logic_rate_snapshot<128>().playback_step();
}
}
