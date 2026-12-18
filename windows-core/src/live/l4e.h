// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string_view>

namespace core::live {
enum L4E : uint32_t {l4e_writer_clean=1,l4e_stream_pool=2,l4e_narrow2=4,l4e_draw_cost=8,l4e_all=15};
inline uint32_t l4e_flags(std::string_view value) {
    if(value=="all")return l4e_all;
    if(value=="none" || value=="off")return 0;
    constexpr std::array names{"writer_clean","stream_pool","narrow2","draw_cost"};
    uint32_t flags=0;
    for(;;) {
        const auto comma=value.find(',');const auto name=value.substr(0,comma);
        const auto found=std::find(names.begin(),names.end(),name);
        if(found==names.end())throw std::runtime_error("CORE_LIVE_L4E requires all, none, off, or writer_clean,stream_pool,narrow2,draw_cost");
        flags|=1u<<unsigned(found-names.begin());if(comma==value.npos)return flags;value.remove_prefix(comma+1);
    }
}
inline uint32_t l4e_flags() {
    static const auto flags=l4e_flags(std::getenv("CORE_LIVE_L4E")?std::getenv("CORE_LIVE_L4E"):"all");return flags;
}
inline bool l4e_check() {
    static const bool check=[] {
        const std::string_view value=std::getenv("CORE_LIVE_L4E_CHECK")?std::getenv("CORE_LIVE_L4E_CHECK"):"0";
        if(value!="0" && value!="1")throw std::runtime_error("CORE_LIVE_L4E_CHECK requires 0 or 1");
        return value=="1";
    }();return check;
}
}
