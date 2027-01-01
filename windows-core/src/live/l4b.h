// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "state.h"
#include <charconv>
#include <cstdlib>
#include <thread>

namespace core::live {
enum L4B : uint32_t { l4b_library=1,l4b_manifest=2,l4b_boot=4,l4b_workers=8,l4b_policy=16,l4b_async_blit=32,l4b_all=63 };
inline uint32_t l4b_flags(std::string_view value) {
    if(value=="all")return l4b_all;
    if(value=="none")return 0;
    constexpr std::array names{"library","manifest","boot","workers","policy","async_blit"};
    uint32_t flags=0;
    for(;;) {
        const auto comma=value.find(',');const auto name=value.substr(0,comma);
        const auto found=std::find(names.begin(),names.end(),name);
        require(found!=names.end(),"CORE_LIVE_L4B requires all, none, or library,manifest,boot,workers,policy,async_blit");
        flags|=1u<<unsigned(found-names.begin());
        if(comma==value.npos)return flags;
        value.remove_prefix(comma+1);
    }
}
// "off" means empty (disabled): Windows cannot hold an empty environment value (setting "" deletes the variable).
inline std::string_view pso_env(const char* name,std::string_view fallback={}) {
    const auto* value=std::getenv(name);if(!value)return fallback;
    const std::string_view v(value);return v=="off"?std::string_view{}:v;
}
inline uint32_t pso_number(std::string_view value,const char* name,uint32_t limit) {
    uint32_t n{};const auto [end,error]=std::from_chars(value.data(),value.data()+value.size(),n);
    if(error!=std::errc{} || end!=value.data()+value.size() || n>limit)throw std::runtime_error(std::string(name)+" is out of range");
    return n;
}
struct L4BConfig {
    uint32_t flags=l4b_all,workers=1,play_workers=3,wait_ms=2,flush_s=30,timeout_s=600,test_delay_ms=0;
    bool skip=true,translate=true,log=false;
};
inline L4BConfig l4b_config(bool force_wait=false) {
    L4BConfig c;c.flags=l4b_flags(pso_env("CORE_LIVE_L4B","all"));
    if(!c.flags){c.skip=false;return c;}
    const auto number=[](const char* name,const char* fallback,uint32_t limit){return pso_number(pso_env(name,fallback),name,limit);};
    const auto policy=pso_env("CORE_LIVE_PSO_POLICY","skip");require(policy=="skip" || policy=="wait","CORE_LIVE_PSO_POLICY requires skip or wait");
    c.skip=(c.flags&l4b_policy) && !force_wait && policy=="skip";
    const unsigned hw=std::thread::hardware_concurrency();
    c.workers=std::clamp(number("CORE_LIVE_PSO_WORKERS",std::to_string(hw>1?hw-1:1).c_str(),UINT32_MAX),1u,11u);
    c.play_workers=std::clamp(number("CORE_LIVE_PSO_WORKERS_PLAY","3",UINT32_MAX),1u,11u);
    // Default 0: a run without the manifest showed 91 of 93 budget waits expiring anyway (compiles take 20-600 ms).
    c.wait_ms=number("CORE_LIVE_PSO_WAIT_MS","0",1000);c.flush_s=number("CORE_LIVE_PSOLIB_FLUSH_S","30",86400);
    c.timeout_s=number("CORE_LIVE_BOOT_TIMEOUT_S","600",86400);c.test_delay_ms=number("CORE_LIVE_PSO_TEST_DELAY_MS","0",60000);
    const auto translate=pso_env("CORE_LIVE_BOOT_TRANSLATE","1"),log=pso_env("CORE_LIVE_PSO_LOG","0");
    require(translate=="0" || translate=="1","CORE_LIVE_BOOT_TRANSLATE requires 0 or 1");
    require(log=="0" || log=="1","CORE_LIVE_PSO_LOG requires 0 or 1");c.translate=translate=="1";c.log=log=="1";
    return c;
}
// Test knob: simulate a cold driver cache by sleeping inside every worker PSO creation (never the render thread).
inline uint32_t pso_fake_compile_ms() {
    const auto value=pso_env("CORE_LIVE_PSO_FAKE_COMPILE_MS","0");
    return value.empty()?0:pso_number(value,"CORE_LIVE_PSO_FAKE_COMPILE_MS",60000);
}
struct PsoBudget {
    double remaining_ms{};
    void charge(double ms) {remaining_ms=std::max(0.0,remaining_ms-ms);}
};
}
