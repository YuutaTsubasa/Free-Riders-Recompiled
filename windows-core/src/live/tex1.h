// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string_view>

namespace core::live {
enum Tex1 : uint32_t {tex1_parallel=1,tex1_early=2,tex1_two_frames=4,tex1_all=3};
inline uint32_t tex1_flags(std::string_view value) {
    if(value=="all")return tex1_all;
    if(value=="none" || value=="off")return 0;
    constexpr std::array names{"parallel","early","two_frames"};
    uint32_t flags=0;
    for(;;) {
        const auto comma=value.find(',');const auto name=value.substr(0,comma);
        const auto found=std::find(names.begin(),names.end(),name);
        if(found==names.end())throw std::runtime_error("CORE_LIVE_TEX1 requires all, none, off, or parallel,early,two_frames");
        flags|=1u<<unsigned(found-names.begin());if(comma==value.npos)return flags;value.remove_prefix(comma+1);
    }
}
inline uint32_t tex1_config() {
    static const auto flags=tex1_flags(std::getenv("CORE_LIVE_TEX1")?std::getenv("CORE_LIVE_TEX1"):"all");return flags;
}
struct Tex1Work {
    double ph_tex_parallel_ms{};
    uint64_t tex_parallel_jobs{},tex_early_jobs{};
};
// shortcut: two_frames keeps the current queue depth, enable only after a separate lifetime/latency gate.
}
