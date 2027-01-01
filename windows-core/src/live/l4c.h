// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "l4e.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <intrin.h>
#include <span>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace core::live {
// B10: a guest allocation only adds pages; the live renderer then revalidates cached textures by hash instead of
// dropping and re-uploading all of them. CORE_LIVE_MAPPING_KEEP=off: every mapping change invalidates, as before.
inline bool mapping_keep_enabled() {
    const char* value=std::getenv("CORE_LIVE_MAPPING_KEEP");
    if(!value || !*value || std::string_view(value)=="on")return true;
    if(std::string_view(value)=="off")return false;
    throw std::runtime_error("CORE_LIVE_MAPPING_KEEP requires on or off");
}
// A guest write that overlaps a cached texture often leaves the texture's bytes as they were (it may share pages with
// the written data): the next bind then compares a hash before decoding again. CORE_LIVE_TEX_REVALIDATE=off: drop at once.
inline bool texture_revalidate_enabled() {
    static const bool enabled=[] {
        const char* value=std::getenv("CORE_LIVE_TEX_REVALIDATE");
        if(!value || !*value || std::string_view(value)=="on")return true;
        if(std::string_view(value)=="off")return false;
        throw std::runtime_error("CORE_LIVE_TEX_REVALIDATE requires on or off");
    }();
    return enabled;
}
enum L4C : uint32_t {
    l4c_counters=1,l4c_direct_snapshot=2,l4c_stream_pool=4,l4c_batch=8,l4c_wake=16,
    l4c_timer=32,l4c_region_cache=64,l4c_mirror_upload=128,l4c_narrow=256,l4c_hash_skip=512,l4c_all=1023
};
inline uint32_t l4c_flags(std::string_view value) {
    if(value=="all")return l4c_all;
    if(value=="none")return 0;
    constexpr std::array names{"counters","direct_snapshot","stream_pool","batch","wake","timer","region_cache","mirror_upload","narrow","hash_skip"};
    uint32_t flags=0;
    for(;;) {
        const auto comma=value.find(',');const auto name=value.substr(0,comma);
        const auto found=std::find(names.begin(),names.end(),name);
        if(found==names.end())throw std::runtime_error("CORE_LIVE_L4C requires all, none, or counters,direct_snapshot,stream_pool,batch,wake,timer,region_cache,mirror_upload,narrow,hash_skip");
        flags|=1u<<unsigned(found-names.begin());if(comma==value.npos)return flags;value.remove_prefix(comma+1);
    }
}
struct L4CConfig {uint32_t flags=l4c_all,batch_draws=8,batch_bytes=256u<<10,big_emit_bytes=256u<<10;bool check=false;};
inline L4CConfig parse_l4c(std::string_view flags,std::string_view check,std::string_view draws,std::string_view kb,std::string_view big) {
    L4CConfig c;c.flags=l4c_flags(flags);
    if(check!="0" && check!="1")throw std::runtime_error("CORE_LIVE_L4C_CHECK requires 0 or 1");c.check=check=="1";
    const auto number=[](std::string_view text,uint32_t limit,const char* error) {
        uint32_t n=0;const auto [end,ec]=std::from_chars(text.data(),text.data()+text.size(),n);
        if(ec!=std::errc{} || end!=text.data()+text.size() || !n || n>limit)throw std::runtime_error(error);return n;
    };
    c.batch_draws=number(draws,UINT32_MAX,"CORE_LIVE_L4C_BATCH_DRAWS requires a positive uint32");
    c.batch_bytes=number(kb,UINT32_MAX/1024,"CORE_LIVE_L4C_BATCH_KB requires positive KB")*1024;
    c.big_emit_bytes=big=="off"?0:number(big,UINT32_MAX/1024,"CORE_LIVE_BIG_EMIT_KB requires positive KB or off")*1024;
    return c;
}
inline const L4CConfig& l4c_config() {
    static const auto config=[] {
        const auto env=[](const char* name,const char* fallback){const char* s=std::getenv(name);return std::string_view(s?s:fallback);};
        auto c=parse_l4c(env("CORE_LIVE_L4C","all"),env("CORE_LIVE_L4C_CHECK","0"),env("CORE_LIVE_L4C_BATCH_DRAWS","8"),env("CORE_LIVE_L4C_BATCH_KB","256"),env("CORE_LIVE_BIG_EMIT_KB","256"));
        c.check|=l4e_check();return c;
    }();return config;
}
struct Recording {
    double record_ms{};
    uint64_t rec_bytes_missing{},rec_bytes_dirty{},rec_bytes_writer{},rec_bytes_inputs{},rec_bytes_device{},rec_bytes_up{};
    uint64_t rec_bytes_vertex{},rec_bytes_index{},rec_commands{},rec_flushes{},rec_wakeups{},rec_dirty_pages{};
    uint64_t rec_narrow_eligible_draws{},rec_narrow_bytes_saved{},rec_hash_equal_pages{},rec_hash_pages{};
    uint64_t l4c_check_mismatches{},l4c_check_races{},l4c_withheld_texture_overlap{};
    uint64_t rec_writer_pages_cleared{},rec_stream_grows{};
    uint64_t rec_stream_presized{},rec_hash_skipped_pages{},rec_writer_edge_pages{},rec_writer_edge_bytes{};
    std::array<double,8> phases_ms{};
    double rec_ph_other_ms{};
};
inline constexpr std::pair<const char*,uint64_t Recording::*> recording_columns[]={
    {"rec_bytes_missing",&Recording::rec_bytes_missing},{"rec_bytes_dirty",&Recording::rec_bytes_dirty},
    {"rec_bytes_writer",&Recording::rec_bytes_writer},{"rec_bytes_inputs",&Recording::rec_bytes_inputs},
    {"rec_bytes_device",&Recording::rec_bytes_device},{"rec_bytes_up",&Recording::rec_bytes_up},
    {"rec_bytes_vertex",&Recording::rec_bytes_vertex},{"rec_bytes_index",&Recording::rec_bytes_index},
    {"rec_commands",&Recording::rec_commands},{"rec_flushes",&Recording::rec_flushes},
    {"rec_wakeups",&Recording::rec_wakeups},{"rec_dirty_pages",&Recording::rec_dirty_pages},
    {"rec_narrow_eligible_draws",&Recording::rec_narrow_eligible_draws},{"rec_narrow_bytes_saved",&Recording::rec_narrow_bytes_saved},
    {"rec_hash_equal_pages",&Recording::rec_hash_equal_pages},{"rec_hash_pages",&Recording::rec_hash_pages},
    {"l4c_check_mismatches",&Recording::l4c_check_mismatches},{"l4c_check_races",&Recording::l4c_check_races},
    {"l4c_withheld_texture_overlap",&Recording::l4c_withheld_texture_overlap},
    {"rec_writer_pages_cleared",&Recording::rec_writer_pages_cleared},{"rec_stream_grows",&Recording::rec_stream_grows}};
// TAIL1 counters go at the very end of the frame log row (after tex1) so existing column positions stay put.
inline constexpr std::pair<const char*,uint64_t Recording::*> tail1_columns[]={
    {"rec_stream_presized",&Recording::rec_stream_presized},{"rec_hash_skipped_pages",&Recording::rec_hash_skipped_pages},
    {"rec_writer_edge_pages",&Recording::rec_writer_edge_pages},{"rec_writer_edge_bytes",&Recording::rec_writer_edge_bytes}};
enum class RecPhase : unsigned {device,plan,copy,push,drain,handover,poll,observer,none};
inline constexpr std::array rec_phase_names{"device","plan","copy","push","drain","handover","poll","observer"};
struct RecordingClock {
    bool enabled;
    RecPhase active=RecPhase::none;
    std::array<uint64_t,8> ticks{};
    uint64_t boundary{},start_tsc{},record_ticks{};
    std::chrono::steady_clock::time_point start;
    explicit RecordingClock(bool enabled):enabled(enabled) {start=std::chrono::steady_clock::now();start_tsc=__rdtsc();}
    void set(RecPhase next) {
        if(!enabled || next==active)return;
        const auto now=__rdtsc();if(active!=RecPhase::none)ticks[unsigned(active)]+=now-boundary;boundary=now;active=next;
    }
    void finish(Recording& r,bool timer) {
        const auto now=std::chrono::steady_clock::now();const auto tsc=__rdtsc();
        const double ratio=tsc>start_tsc?std::chrono::duration<double,std::milli>(now-start).count()/double(tsc-start_tsc):0;
        if(timer)r.record_ms=double(record_ticks)*ratio;
        r.rec_ph_other_ms=r.record_ms;
        for(size_t i=0;i<ticks.size();++i){r.phases_ms[i]=double(ticks[i])*ratio;r.rec_ph_other_ms-=r.phases_ms[i];}
        ticks={};record_ticks=0;start=now;start_tsc=tsc;
    }
};
struct RecScope {
    RecordingClock* clock;RecPhase previous;
    RecScope(RecordingClock* clock,RecPhase next):clock(clock),previous(clock?clock->active:RecPhase::none){if(clock)clock->set(next);}
    ~RecScope(){if(clock)clock->set(previous);}
};
// Values are mirror offsets (E0000000 maps to 4096), not guest addresses.
struct SentHashes {
    std::vector<uint64_t> pages;
    void clear(){std::fill(pages.begin(),pages.end(),0);}
    void invalidate(uint32_t address,uint32_t length) {
        if(pages.empty() || !length)return;
        for(uint32_t p=address/4096;p<=(uint64_t(address)+length-1)/4096;++p)pages[p]=0;
    }
};
struct NarrowRange {uint32_t first{},length{};bool eligible=false;};
struct IndexBounds {uint64_t lo=UINT64_MAX,hi=0;bool valid=false;};
inline IndexBounds index_bounds(std::span<const std::byte> bytes,uint32_t width,int32_t base) {
    IndexBounds result;if((width!=2 && width!=4) || bytes.empty() || bytes.size()%width)return result;
    for(size_t at=0;at<bytes.size();at+=width) {
        uint32_t n=0;for(uint32_t b=0;b<width;++b)n=(n<<8)|uint8_t(bytes[at+b]);
        const auto vertex=int64_t(n)+base;if(vertex<0 || vertex>0xFFFFFF)return {};
        result.lo=std::min(result.lo,uint64_t(vertex));result.hi=std::max(result.hi,uint64_t(vertex));
    }
    result.valid=true;return result;
}
// Inclusive vertex bounds; float(SV_VertexID) can round upward above 2^24.
inline NarrowRange narrow_fetch(uint32_t bytes,uint32_t stride,int32_t offset,uint32_t size,uint64_t lo,uint64_t hi,bool rounded=false) {
    if(!stride || offset<0 || !size || lo>hi || hi>0xFFFFFFu || (rounded && hi>=0x800000u))return {};
    const uint64_t at=uint64_t(offset)*4;
    if(at>bytes || size>bytes-at)return {0,0,true};
    const auto last=(bytes-at-size)/stride;
    if(lo>last)return {0,0,true};hi=std::min(hi,uint64_t(last));
    const auto first=lo*stride,end=std::min(uint64_t(bytes),(hi*stride+at+size+3)&~uint64_t(3));
    return {uint32_t(first&~uint64_t(3)),uint32_t(end-(first&~uint64_t(3))),true};
}
}
