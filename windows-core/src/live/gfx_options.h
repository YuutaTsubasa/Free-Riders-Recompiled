// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace core::live {
// Graphics switches fixed at startup. Each default is the game's own behaviour, so on/off can be measured.
// CORE_ANISOTROPY: the level forced on guest textures, which never ask for it; 0 leaves every descriptor as translated.
inline uint32_t anisotropy_level(std::string_view value) {
    for(const auto [text,level]:{std::pair{"0",0u},std::pair{"2",2u},std::pair{"4",4u},std::pair{"8",8u},std::pair{"16",16u}})
        if(value==text)return level;
    throw std::runtime_error("CORE_ANISOTROPY requires 0, 2, 4, 8 or 16");
}
inline uint32_t anisotropy_config() {
    const auto* value=std::getenv("CORE_ANISOTROPY");return anisotropy_level(value?value:"0");
}
// CORE_SHADOW_SCALE: follow (0, the Render Size scale) or a whole multiple of the guest shadow map, whatever Render Size is.
inline uint32_t shadow_scale_level(std::string_view value) {
    for(const auto [text,level]:{std::pair{"follow",0u},std::pair{"1",1u},std::pair{"2",2u},std::pair{"4",4u}})
        if(value==text)return level;
    throw std::runtime_error("CORE_SHADOW_SCALE requires follow, 1, 2 or 4");
}
inline uint32_t shadow_scale_config() {
    const auto* value=std::getenv("CORE_SHADOW_SCALE");return shadow_scale_level(value?value:"follow");
}
// sub_8244A240's sizes: 768x768, or 256x256 with several viewports. A pass's color, depth and resolve destination all
// have this size, so the extent alone keeps them together on every path. Logged runs show no other surface of these
// sizes, and no 256x256 at all; a false match would still be self-consistent, only at the wrong resolution.
constexpr bool shadow_surface(uint32_t width,uint32_t height) {return width==height && (width==768 || width==256);}
// CORE_RADIAL_BLUR: 1 keeps the game's radial blur draw (sub_82446B80), 0 skips only that draw.
inline bool radial_blur_enabled(std::string_view value) {
    if(value=="1")return true;
    if(value=="0")return false;
    throw std::runtime_error("CORE_RADIAL_BLUR requires 0 or 1");
}
inline bool radial_blur_config() {
    const auto* value=std::getenv("CORE_RADIAL_BLUR");return radial_blur_enabled(value?value:"1");
}
// CORE_MSAA: host samples of the passes the guest itself multisamples; 0 keeps one sample everywhere.
inline uint32_t msaa_level(std::string_view value) {
    for(const auto [text,level]:{std::pair{"0",0u},std::pair{"2",2u},std::pair{"4",4u},std::pair{"8",8u}})
        if(value==text)return level;
    throw std::runtime_error("CORE_MSAA requires 0, 2, 4 or 8");
}
inline uint32_t msaa_config() {
    const auto* value=std::getenv("CORE_MSAA");return msaa_level(value?value:"0");
}
// The level that runs: the request, or the highest supported one below it; 0 when there is none. Supported levels are a
// mask of the sample counts themselves (2|4|8), never a reason to fail the boot.
constexpr uint32_t msaa_step_down(uint32_t requested,uint32_t supported) {
    for(;requested>=2;requested/=2)if(supported&requested)return requested;
    return 0;
}
// CORE_TRANSPARENCY_AA: FULL (1) covers multisampled alpha tests; CLEAR (3) skips additive RT0 blends.
inline uint32_t transparency_aa_enabled(std::string_view value) {
    if(value=="3" || value=="clear")return 3;
    if(value=="1" || value=="full")return 1;
    if(value=="0" || value=="off")return 0;
    throw std::runtime_error("CORE_TRANSPARENCY_AA requires 0/off, 3/clear or 1/full; 2 (NOBLEND) was removed");
}
inline uint32_t transparency_aa_config() {
    const auto* value=std::getenv("CORE_TRANSPARENCY_AA");return transparency_aa_enabled(value?value:"0");
}
enum class GfxOption:uint8_t {anisotropy,shadow_scale,msaa,transparency_aa,resolution};
struct GfxValues {
    uint32_t anisotropy=0,shadow_scale=0,msaa=0,transparency_aa=0;
    uint32_t resolution=0; // Render Size: percent of the output height, 25 steps (upstream launcher); 0 = Original 720 lines
    bool operator==(const GfxValues&) const=default;
};
inline constexpr std::array gfx_all{GfxOption::anisotropy,GfxOption::shadow_scale,GfxOption::msaa,GfxOption::transparency_aa,GfxOption::resolution};
constexpr const char* gfx_name(GfxOption option) {
    return option==GfxOption::anisotropy?"anisotropy":option==GfxOption::shadow_scale?"shadow_scale":option==GfxOption::msaa?"msaa":option==GfxOption::resolution?"resolution_scale":"transparency_aa";
}
// The next value, wrapping. MSAA offers only what the mask of supported levels (2|4|8) holds.
constexpr GfxValues gfx_next(GfxValues v,GfxOption option,uint32_t msaa_supported,int direction=1) {
    const auto after=[direction](uint32_t now,auto levels) {
        for(size_t i=0;i<levels.size();++i)if(levels[i]==now)return levels[(i+levels.size()+(direction<0?-1:1))%levels.size()];
        return levels[0];
    };
    switch(option) {
    case GfxOption::anisotropy:v.anisotropy=after(v.anisotropy,std::array{0u,2u,4u,8u,16u});break;
    case GfxOption::shadow_scale:v.shadow_scale=after(v.shadow_scale,std::array{0u,1u,2u,4u});break;
    case GfxOption::msaa:{
        uint32_t next=0;
        if(direction<0){for(const auto level:{2u,4u,8u})if((!v.msaa || level<v.msaa) && (msaa_supported&level))next=level;}
        else for(const auto level:{8u,4u,2u})if(level>v.msaa && (msaa_supported&level))next=level;
        v.msaa=next;break;
    }
    case GfxOption::transparency_aa:v.transparency_aa=after(v.transparency_aa,std::array{0u,3u,1u});break;
    case GfxOption::resolution:v.resolution=after(v.resolution,std::array{0u,25u,50u,75u,100u,125u,150u,175u,200u,225u,250u,275u,300u});break;
    }
    return v;
}
inline std::string gfx_value(const GfxValues& v,GfxOption option) {
    switch(option) {
    case GfxOption::anisotropy:return std::to_string(v.anisotropy);
    case GfxOption::shadow_scale:return v.shadow_scale?std::to_string(v.shadow_scale):"follow";
    case GfxOption::msaa:return std::to_string(v.msaa);
    // Render Size: its own text (it showed Transparency AA's value, "3", and never seemed to change; Z13, 2026-11-28).
    case GfxOption::resolution:return v.resolution?std::to_string(v.resolution)+"%":"Original";
    default:return std::to_string(v.transparency_aa);
    }
}
}
