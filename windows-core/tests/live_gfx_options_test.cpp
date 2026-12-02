// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/gfx_options.h"
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>
#define CHECK(x) do {if(!(x))throw std::runtime_error(#x);} while(0)
using namespace core::live;
template<class F> void rejects(F f){bool rejected=false;try{f();}catch(const std::runtime_error&){rejected=true;}CHECK(rejected);}
int main() try {
    for(uint32_t level:{0u,2u,4u,8u,16u})CHECK(anisotropy_level(std::to_string(level))==level);
    for(const auto text:{"", "1", "3", "32", "02", "16x", " 4", "-2", "off"})rejects([&]{anisotropy_level(text);});
    _putenv_s("CORE_ANISOTROPY","");CHECK(anisotropy_config()==0); // The default keeps the translated samplers.
    _putenv_s("CORE_ANISOTROPY","8");CHECK(anisotropy_config()==8);
    _putenv_s("CORE_ANISOTROPY","7");rejects([]{anisotropy_config();});_putenv_s("CORE_ANISOTROPY","");
    CHECK(shadow_scale_level("follow")==0);
    for(uint32_t level:{1u,2u,4u})CHECK(shadow_scale_level(std::to_string(level))==level);
    for(const auto text:{"", "0", "3", "8", "Follow", "2x", " 1", "768"})rejects([&]{shadow_scale_level(text);});
    _putenv_s("CORE_SHADOW_SCALE","");CHECK(shadow_scale_config()==0); // The default keeps the Render Size scale.
    _putenv_s("CORE_SHADOW_SCALE","4");CHECK(shadow_scale_config()==4);
    _putenv_s("CORE_SHADOW_SCALE","3");rejects([]{shadow_scale_config();});_putenv_s("CORE_SHADOW_SCALE","");
    static_assert(shadow_surface(768,768) && shadow_surface(256,256));
    // Every other size the logged runs bind or resolve, scene depth's 880x720 first.
    for(const auto [width,height]:{std::pair{880u,720u},std::pair{1280u,720u},std::pair{440u,720u},std::pair{512u,256u},std::pair{112u,92u},std::pair{110u,90u},
        std::pair{55u,45u},std::pair{64u,64u},std::pair{16u,16u},std::pair{4u,4u},std::pair{1u,1u},std::pair{768u,720u},std::pair{768u,256u},std::pair{256u,768u},std::pair{2560u,720u}})
        CHECK(!shadow_surface(width,height));
    CHECK(radial_blur_enabled("1") && !radial_blur_enabled("0"));
    for(const auto text:{"", "2", "on", "off", "true", " 0", "00"})rejects([&]{radial_blur_enabled(text);});
    _putenv_s("CORE_RADIAL_BLUR","");CHECK(radial_blur_config()); // The default keeps the draw.
    _putenv_s("CORE_RADIAL_BLUR","0");CHECK(!radial_blur_config());
    _putenv_s("CORE_RADIAL_BLUR","off");rejects([]{radial_blur_config();});_putenv_s("CORE_RADIAL_BLUR","");
    for(uint32_t level:{0u,2u,4u,8u})CHECK(msaa_level(std::to_string(level))==level);
    for(const auto text:{"", "1", "3", "16", "02", "4x", " 2", "-2", "off"})rejects([&]{msaa_level(text);});
    _putenv_s("CORE_MSAA","");CHECK(msaa_config()==0); // The default keeps one sample.
    _putenv_s("CORE_MSAA","8");CHECK(msaa_config()==8);
    _putenv_s("CORE_MSAA","6");rejects([]{msaa_config();});_putenv_s("CORE_MSAA","");
    for(uint32_t level:{0u,3u,1u})CHECK(transparency_aa_enabled(std::to_string(level))==level);
    for(const auto text:{"", "4", "-1", "on", "2", "true", " 1", "01", "02", "03", "3x", "2x"})rejects([&]{transparency_aa_enabled(text);});
    CHECK(transparency_aa_enabled("off")==0 && transparency_aa_enabled("clear")==3 && transparency_aa_enabled("full")==1);
    _putenv_s("CORE_TRANSPARENCY_AA","");CHECK(!transparency_aa_config()); // The default keeps the alpha test alone.
    _putenv_s("CORE_TRANSPARENCY_AA","1");CHECK(transparency_aa_config()==1);
    _putenv_s("CORE_TRANSPARENCY_AA","2");rejects([]{transparency_aa_config();});
    _putenv_s("CORE_TRANSPARENCY_AA","3");CHECK(transparency_aa_config()==3);
    _putenv_s("CORE_TRANSPARENCY_AA","yes");rejects([]{transparency_aa_config();});_putenv_s("CORE_TRANSPARENCY_AA","");
    for(const auto option:gfx_all)for(uint32_t supported:{0u,2u,4u,8u,2u|8u,14u}) {
        auto v=GfxValues{};
        do {const auto next=gfx_next(v,option,supported);CHECK(gfx_next(next,option,supported,-1)==v);v=next;}while(v!=GfxValues{});
    }
    // Every press moves one option to its next value, and a whole round comes back to where it began.
    const auto steps=[](GfxOption option,uint32_t supported,GfxValues v,auto read) {
        std::vector<uint32_t> out;const auto start=v;
        do {out.push_back(read(v));auto next=gfx_next(v,option,supported);auto same=next;
            if(option==GfxOption::anisotropy)same.anisotropy=v.anisotropy;else if(option==GfxOption::shadow_scale)same.shadow_scale=v.shadow_scale;
            else if(option==GfxOption::msaa)same.msaa=v.msaa;else same.transparency_aa=v.transparency_aa;
            CHECK(same==v);v=next;}while(!(v==start));
        return out;
    };
    const GfxValues others{4,2,2,true};
    const auto af=[](const GfxValues& v){return v.anisotropy;};const auto shadow=[](const GfxValues& v){return v.shadow_scale;};
    const auto samples=[](const GfxValues& v){return v.msaa;};const auto taa=[](const GfxValues& v){return uint32_t(v.transparency_aa);};
    CHECK((steps(GfxOption::anisotropy,14,GfxValues{0,2,2,true},af)==std::vector<uint32_t>{0,2,4,8,16}));
    CHECK((steps(GfxOption::anisotropy,14,GfxValues{16,2,2,true},af)==std::vector<uint32_t>{16,0,2,4,8}));
    CHECK((steps(GfxOption::shadow_scale,14,GfxValues{4,0,2,true},shadow)==std::vector<uint32_t>{0,1,2,4}));
    CHECK((steps(GfxOption::msaa,14,GfxValues{4,2,0,true},samples)==std::vector<uint32_t>{0,2,4,8}));
    CHECK((steps(GfxOption::msaa,14,others,samples)==std::vector<uint32_t>{2,4,8,0}));
    CHECK((steps(GfxOption::msaa,2|8,GfxValues{4,2,0,true},samples)==std::vector<uint32_t>{0,2,8})); // Only what the hardware has.
    CHECK((steps(GfxOption::msaa,4,GfxValues{4,2,0,true},samples)==std::vector<uint32_t>{0,4}));
    CHECK((steps(GfxOption::msaa,0,GfxValues{4,2,0,true},samples)==std::vector<uint32_t>{0}));
    CHECK((steps(GfxOption::transparency_aa,14,GfxValues{4,2,2,0},taa)==std::vector<uint32_t>{0,3,1}));
    CHECK((steps(GfxOption::transparency_aa,14,others,taa)==std::vector<uint32_t>{1,0,3}));
    CHECK((steps(GfxOption::transparency_aa,0,GfxValues{4,2,0,3},taa)==std::vector<uint32_t>{3,1,0}));
    CHECK(gfx_value(GfxValues{},GfxOption::shadow_scale)=="follow" && gfx_value(GfxValues{0,4},GfxOption::shadow_scale)=="4" && gfx_value(GfxValues{16},GfxOption::anisotropy)=="16");
    for(uint32_t level:{0u,3u,1u})CHECK(gfx_value(GfxValues{0,0,0,level},GfxOption::transparency_aa)==std::to_string(level));
    // Render Size has its own text (it once showed Transparency AA's value).
    CHECK(gfx_value(GfxValues{0,0,0,3,0},GfxOption::resolution)=="Original" && gfx_value(GfxValues{0,0,0,3,125},GfxOption::resolution)=="125%");
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
