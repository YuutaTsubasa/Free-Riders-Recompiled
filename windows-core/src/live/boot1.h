// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "state.h"
#include <cstdlib>

namespace core::live {
enum Boot1 : uint32_t { boot1_screen=1,boot1_parallel_load=2,boot1_lazy=4,boot1_all=7 };
inline uint32_t boot1_flags(std::string_view value) {
    if(value=="all")return boot1_all;
    if(value=="none" || value=="off")return 0;
    constexpr std::array names{"screen","parallel_load","lazy"};
    uint32_t flags=0;
    for(;;) {
        const auto comma=value.find(',');const auto name=value.substr(0,comma);
        const auto found=std::find(names.begin(),names.end(),name);
        require(found!=names.end(),"CORE_LIVE_BOOT1 requires all, none, off, or screen,parallel_load,lazy");
        flags|=1u<<unsigned(found-names.begin());
        if(comma==value.npos)return flags;
        value.remove_prefix(comma+1);
    }
}
inline uint32_t boot1_config() {
    const auto* value=std::getenv("CORE_LIVE_BOOT1");return boot1_flags(value?value:"all");
}
}
