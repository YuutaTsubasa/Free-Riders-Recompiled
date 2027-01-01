// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "shader_library.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <string_view>
#include <unordered_set>

namespace sfr::shaders {
struct PsDiagnostic {
    bool id=false;
    std::vector<uint64_t> highlight;
    bool active() const {return id || !highlight.empty();}
    bool selected(uint64_t hash) const {return std::binary_search(highlight.begin(),highlight.end(),hash);}
};
inline PsDiagnostic parse_ps_diagnostic(std::string_view id,std::string_view list) {
    PsDiagnostic result;
    if(id=="on" || id=="1")result.id=true;
    else if(!id.empty() && id!="off" && id!="0")throw std::invalid_argument("CORE_PS_ID requires on or off");
    while(!list.empty()) {
        const auto comma=list.find(',');auto hash=list.substr(0,comma);uint64_t value=0;
        if(hash.starts_with("0x") || hash.starts_with("0X"))hash.remove_prefix(2);
        const auto [end,error]=std::from_chars(hash.data(),hash.data()+hash.size(),value,16);
        if(hash.size()!=16 || error!=std::errc{} || end!=hash.data()+hash.size())
            throw std::invalid_argument("CORE_PS_HIGHLIGHT requires comma-separated 16-digit shader hashes");
        result.highlight.push_back(value);
        if(comma==list.npos)break;
        list.remove_prefix(comma+1);
        if(list.empty())throw std::invalid_argument("CORE_PS_HIGHLIGHT has an empty hash");
    }
    std::sort(result.highlight.begin(),result.highlight.end());
    result.highlight.erase(std::unique(result.highlight.begin(),result.highlight.end()),result.highlight.end());
    return result;
}
inline const PsDiagnostic& ps_diagnostic() {
    static const auto config=[] {
        const auto* id=std::getenv("CORE_PS_ID");const auto* list=std::getenv("CORE_PS_HIGHLIGHT");
        return parse_ps_diagnostic(id?id:"",list?list:"");
    }();
    return config;
}
inline std::array<unsigned,3> ps_id_rgb(uint64_t hash) {
    hash=(hash^(hash>>30))*0xbf58476d1ce4e5b9ull;
    hash=(hash^(hash>>27))*0x94d049bb133111ebull;hash^=hash>>31;
    return {32+unsigned(hash&255)*192/256,32+unsigned((hash>>8)&255)*192/256,32+unsigned((hash>>16)&255)*192/256};
}
inline std::filesystem::path ps_diagnostic_cache_path(std::filesystem::path path,const PsDiagnostic& config=ps_diagnostic()) {
    if(path.empty() || !config.active())return path;
    if(config.id)path+=".ps-id-v1";
    if(!config.highlight.empty()) {
        // Canonical list identity; no per-draw list scans and no dependence on hash-list ordering.
        uint64_t hash=14695981039346656037ull;
        for(auto value:config.highlight)for(unsigned i=0;i<8;++i){hash^=(value>>(8*i))&255;hash*=1099511628211ull;}
        char suffix[48];std::snprintf(suffix,sizeof(suffix),".ps-highlight-v1-%016llx",static_cast<unsigned long long>(hash));path+=suffix;
    }
    return path;
}
inline void log_ps_diagnostic(const ShaderKey& key) {
    const auto& config=ps_diagnostic();
    if(key.type!=ShaderType::pixel || !config.active())return;
    static std::mutex mutex;static std::unordered_set<uint64_t> logged;
    std::lock_guard lock(mutex);if(!logged.insert(key.hash).second)return;
    const bool selected=config.selected(key.hash);
    if(!config.id && !selected)return;
    const auto rgb=selected?std::array<unsigned,3>{0,255,0}:ps_id_rgb(key.hash);
    std::fprintf(stderr,"CORE_PS_ID hash=%016llX rgb=%u,%u,%u alpha=255 mode=%s\n",
        static_cast<unsigned long long>(key.hash),rgb[0],rgb[1],rgb[2],selected?"highlight":"id");
}
inline bool apply_ps_diagnostic(std::string& text,const ShaderKey& key,const PsDiagnostic& config) {
    if(key.type!=ShaderType::pixel || !config.active())return false;
    const bool selected=config.selected(key.hash);if(!config.id && !selected)return false;
    const auto rgb=selected?std::array<unsigned,3>{0,255,0}:ps_id_rgb(key.hash);
    std::string code;
    // Preserve original alpha tests/discards and depth; override colour after target exponent scaling.
    for(unsigned target=0;target<4;++target) {
        const auto field="oC"+std::to_string(target);
        if(text.find("float4 "+field+" :")==text.npos)continue;
        code+="output."+field+" = float4("+std::to_string(rgb[0])+".0/255.0, "+std::to_string(rgb[1])+".0/255.0, "+std::to_string(rgb[2])+".0/255.0, 1.0); ";
    }
    size_t at=0;bool changed=false;
    while((at=text.find("return output;",at))!=text.npos){text.insert(at,code);at+=code.size()+14;changed|=!code.empty();}
    return changed;
}
}
