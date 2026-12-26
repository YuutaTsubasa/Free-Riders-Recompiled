// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace core::live {
enum L4D : uint32_t {l4d_layout=1,l4d_decode=2,l4d_placed=4,l4d_parallel=8,l4d_all=7};
inline uint32_t l4d_flags(std::string_view value) {
    if(value=="all")return l4d_all;
    if(value=="none" || value=="off")return 0;
    constexpr std::array names{"layout","decode","placed","parallel"};
    uint32_t flags=0;
    for(;;) {
        const auto comma=value.find(',');const auto name=value.substr(0,comma);
        const auto found=std::find(names.begin(),names.end(),name);
        if(found==names.end())throw std::runtime_error("CORE_LIVE_L4D requires all, none, off, or layout,decode,placed,parallel");
        flags|=1u<<unsigned(found-names.begin());if(comma==value.npos)return flags;value.remove_prefix(comma+1);
    }
}
inline uint32_t l4d_config() {
    static const auto flags=l4d_flags(std::getenv("CORE_LIVE_L4D")?std::getenv("CORE_LIVE_L4D"):"all");return flags;
}
struct TextureWork {
    uint64_t tex_new{},tex_new_bytes{},tex_heap_bytes{},tex_heap_chunks{},tex_placed{},tex_committed_fallback{},tex_stale_kept{},tex_stale_changed{};
    double ph_tex_layout_ms{},ph_tex_decode_ms{},ph_tex_create_ms{},ph_tex_copy_ms{};
};
inline constexpr std::pair<const char*,uint64_t TextureWork::*> texture_work_counts[]{
    {"tex_new",&TextureWork::tex_new},{"tex_new_bytes",&TextureWork::tex_new_bytes},
    {"tex_heap_bytes",&TextureWork::tex_heap_bytes},{"tex_heap_chunks",&TextureWork::tex_heap_chunks},
    {"tex_placed",&TextureWork::tex_placed},{"tex_committed_fallback",&TextureWork::tex_committed_fallback},
    {"tex_stale_kept",&TextureWork::tex_stale_kept},{"tex_stale_changed",&TextureWork::tex_stale_changed}};
inline constexpr std::pair<const char*,double TextureWork::*> texture_work_phases[]{
    {"ph_tex_layout_ms",&TextureWork::ph_tex_layout_ms},{"ph_tex_decode_ms",&TextureWork::ph_tex_decode_ms},
    {"ph_tex_create_ms",&TextureWork::ph_tex_create_ms},{"ph_tex_copy_ms",&TextureWork::ph_tex_copy_ms}};
struct TextureWorkScope {
    double& ms;
    std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();
    explicit TextureWorkScope(double& ms):ms(ms){}
    ~TextureWorkScope(){ms+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();}
};
// shortcut: parallel is a reserved opt-in with no workers, implement only after a measured gate win.
}
