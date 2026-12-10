// SPDX-License-Identifier: GPL-3.0-or-later
// W1 widescreen: logical width, race layout, settings parsing, Scale with a wide logical width, presentation.
#include "live/aspect.h"
#include "live/scale.h"
#include "live/surface.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <iostream>
#include <stdexcept>
#include <utility>
#define CHECK(x) do {if(!(x))throw std::runtime_error(#x);} while(0)
using namespace core::live;

static_assert(middle_origin(2560)==0.25f && middle_origin(1280)==0.0f && middle_origin(3840)==1280.0f/3840);
static_assert(wide_width(1920,1080)==1280 && wide_width(5120,2880)==1280 && wide_width(1280,1024)==1280);
static_assert(wide_width(2560,720)==2560 && wide_width(5120,1440)==2560 && wide_width(3440,1440)==1720);
static_assert(wide_width(2560,1080)==1706 && wide_width(1920,1079)==1280 && wide_width(7680,720)==7680);
static_assert(wide_width(16384,720)==8192 && wide_width(0,720)==1280 && wide_width(2560,0)==1280);
// Live crop: a 16:9 window on a 2560 frame shows 1280 of it, a wider one all of it, a 16:9 frame always all.
static_assert(visible_width(1920,1080,2560)==1280 && visible_width(5120,1440,2560)==2560 && visible_width(7680,1080,2560)==2560);
static_assert(visible_width(3440,1440,2560)==1720 && visible_width(800,800,2560)==1280 && visible_width(1920,1080,1280)==1280);
static_assert(visible_width(0,0,2560)==2560);
static_assert(race_width(1280)==880 && race_width(1000)==880);
static_assert(race_width(2560)==1762 && race_width(1720)==1182 && race_width(1706)==1172);
constexpr bool even_widths() {
    for(uint32_t w=640;w<=16384;w+=37)for(uint32_t h:{480u,720u,1080u,1440u,2160u}) {
        const auto x=wide_width(w,h);
        if(x%2 || x<1280 || x>8192)return false;
        const auto r=race_width(x);
        if(r%2 || (x>1280 && (r/2==880 || r/2==1280)) || r>x)return false;
    }
    return true;
}
static_assert(even_widths());
constexpr AspectChoice original{false};
static_assert(logical_width(original,5120,1440)==1280 && logical_width(AspectChoice{},5120,1440)==2560);
static_assert(logical_width(AspectChoice{true,21,9},1920,1080)==1680 && logical_width(AspectChoice{true,32,9},2560,1440)==2560);
static_assert(logical_width(AspectChoice{true,4,3},5120,1440)==1280);
// Render Size percent with a wide logical width: 100% maps the logical width onto the output width.
static_assert(output_scale(2560,100,2560)==Scale(1) && output_scale(720,100,720)==Scale(1));
static_assert(output_scale(5120,100,2560)==Scale(2) && output_scale(3440,100,1720)==Scale(2));
static_assert(output_scale(5120,75,2560)==Scale(3,2) && output_scale(5120,0,2560)==Scale(1));
static_assert(output_scale(16384,300,8192).extent(8192)==16384 && Scale(4).fitted(8192).extent(8192)==16384);
// B4 wide resolve: the race's whole-screen 880x720 resolve of the 1762-wide buffer (W=2560) covers the buffer.
static_assert(wide_resolve_width(2560,1762,880,720,true)==1762 && wide_resolve_width(1720,1182,880,720,true)==1182);
// 16:9 never widens, nor partial rectangles, other sizes, menus' 1280 views, an 880 view of the W-wide buffer.
static_assert(wide_resolve_width(1280,880,880,720,true)==0 && wide_resolve_width(1280,1280,1280,720,true)==0);
static_assert(wide_resolve_width(2560,1762,880,720,false)==0 && wide_resolve_width(2560,1762,880,360,true)==0);
static_assert(wide_resolve_width(2560,1762,440,720,true)==0 && wide_resolve_width(2560,1762,1280,720,true)==0);
static_assert(wide_resolve_width(2560,2560,1280,720,true)==0 && wide_resolve_width(1706,1706,1280,720,true)==0);
static_assert(wide_resolve_width(2560,2560,880,720,true)==0 && wide_resolve_width(2560,880,880,720,true)==0);
static_assert(wide_resolve_width(2560,1762,768,768,true)==0 && wide_resolve_width(2560,1762,1762,720,true)==0);
constexpr bool wide_resolve_shapes() {
    for(uint32_t w=1282;w<=8192;w+=2) {
        if(wide_resolve_width(w,race_width(w),880,720,true)!=race_width(w))return false;
        if(wide_resolve_width(w,w,880,720,true) || wide_resolve_width(w,w,1280,720,true) || wide_resolve_width(w,race_width(w),1280,720,true))return false;
    }
    return true;
}
static_assert(wide_resolve_shapes());
// Readback columns: nearest centre, monotonic, inside the wide image; identity when the widths match.
static_assert(wide_resolve_column(0,880,1762)==1 && wide_resolve_column(879,880,1762)==1760 && wide_resolve_column(5,7,7)==5);
static_assert(wide_resolve_column(0,0,10)==0 && wide_resolve_column(9,10,0)==0);
constexpr bool wide_resolve_columns() {
    for(uint32_t narrow:{880u,1760u,1280u})for(uint32_t wide:{1762u,3524u,2560u,8192u}) {
        if(wide<narrow)continue;uint32_t last=0;
        for(uint32_t c=0;c<narrow;++c){const auto at=wide_resolve_column(c,narrow,wide);if(at>=wide || (c && at<last))return false;last=at;}
    }
    for(uint32_t c=0;c<1280;++c)if(wide_resolve_column(c,1280,1280)!=c)return false;
    return true;
}
static_assert(wide_resolve_columns());
// A guest render-surface header (big-endian words) as the title writes it: pitch/mode at +24, base/format at +28,
// extent at +36, guest format at +40, EDRAM length at +44.
static std::array<std::byte,48> surface_header(uint32_t width,uint32_t height,uint32_t samples_mode,uint32_t base,uint32_t length) {
    std::array<std::byte,48> h{};
    const auto put=[&](size_t at,uint32_t v){for(int i=0;i<4;++i)h[at+i]=std::byte(v>>(24-8*i));};
    put(0,0x00100004);put(24,(samples_mode<<16)|width);put(28,base);put(36,((width-1)<<18)|((height-1)<<3));
    put(40,0x28280186);put(44,length);return h;
}
static bool accepted(const std::array<std::byte,48>& h) {
    try {(void)surface_key(h,false);return true;}catch(const std::runtime_error&){return false;}
}
int main() try {
    // B4 readback of a widened resolve: nearest columns of each row, any pixel size, short input rejected.
    {
        const std::array<std::byte,12> wide{std::byte(0),std::byte(1),std::byte(2),std::byte(3),std::byte(4),std::byte(5),
            std::byte(10),std::byte(11),std::byte(12),std::byte(13),std::byte(14),std::byte(15)};
        const auto one=wide_resolve_squeeze(wide,3,6,2,1);
        CHECK(one.size()==6 && one[0]==std::byte(1) && one[1]==std::byte(3) && one[2]==std::byte(5) && one[3]==std::byte(11) && one[5]==std::byte(15));
        const auto two=wide_resolve_squeeze(wide,1,3,2,2);
        CHECK(two.size()==4 && two[0]==std::byte(2) && two[1]==std::byte(3) && two[2]==std::byte(12) && two[3]==std::byte(13));
        const auto same=wide_resolve_squeeze(wide,6,6,2,1);CHECK(std::equal(same.begin(),same.end(),wide.begin()));
        bool short_input=false;try{(void)wide_resolve_squeeze(wide,3,6,3,1);}catch(const std::runtime_error&){short_input=true;}CHECK(short_input);
    }
    // EDRAM sizing (W1 decision): the 2048-tile EDRAM is kept. The largest surfaces the title allocated in the W=2560
    // probe were 880x720 2xMSAA at base 0 (990 tiles) and 768x768 shadow depth at base 480 (960 tiles end).
    CHECK(edram_tiles==2048);
    const auto race=surface_key(surface_header(880,720,1,0,880*720*4*2),false);
    CHECK(race.width==880 && race.height==720 && race.samples==2 && race.length/edram_tile_bytes==990);
    CHECK(accepted(surface_header(1280,720,1,0,1280*720*4*2)));   // 16:9 2xMSAA: 1440 tiles
    // A W-wide 2xMSAA surface would not fit (2880 tiles) and is counted as unsupported, never silently wrapped.
    CHECK(!accepted(surface_header(2560,720,1,0,2560*720*4*2)));
    CHECK(!accepted(surface_header(880,720,1,1100,880*720*4*2)));
    CHECK(accepted(surface_header(880,720,1,2048-990,880*720*4*2)));
    uint32_t w=0,h=0;
    CHECK(parse_ratio("21:9",w,h) && w==21 && h==9);
    CHECK(parse_ratio("32:9",w,h) && w==32 && h==9);
    CHECK(parse_ratio("9999:1",w,h) && w==9999 && h==1);
    for(const auto text:{"","21","21:","::",":9","0:9","21:0","21/9","21:9 ","-21:9","10000:9","21:9:1","a:b"}) {
        w=h=7;CHECK(!parse_ratio(text,w,h) && w==7 && h==7);
    }
    CHECK(parse_size("2560x720",w,h) && w==2560 && h==720);
    CHECK(parse_size("3440x1440",w,h) && w==3440 && h==1440);
    for(const auto text:{"","2560","2560x","x720","159x720","2560x159","16385x720","2560X720","2560x720x1","25 60x720"}) {
        w=h=7;CHECK(!parse_size(text,w,h) && w==7 && h==7);
    }
    // 16:9 presentation must stay bit-identical to the former letterbox formula.
    for(const auto [ow,oh]:{std::pair{5120u,1440u},{1920u,1080u},{2560u,720u},{1000u,1000u},{3441u,1439u}}) {
        const float scale=std::min(float(ow)/1280,float(oh)/720);
        const auto p=placement(ow,oh,1280);
        CHECK(p.x==(ow-1280*scale)/2 && p.y==(oh-720*scale)/2 && p.width==1280*scale && p.height==720*scale);
    }
    // A matching shape fills the window; a narrower one is pillarboxed, a wider one letterboxed.
    auto p=placement(2560,720,2560);CHECK(p.x==0 && p.y==0 && p.width==2560 && p.height==720);
    p=placement(3440,1440,1720);CHECK(p.x==0 && p.y==0 && p.width==3440 && p.height==1440);
    p=placement(2560,1440,1680);CHECK(p.width==2560 && p.height>1096 && p.height<1098 && p.y>171 && p.y<172);
    p=placement(5120,1440,1280);CHECK(p.x==1280 && p.width==2560 && p.height==1440);
    // 16:9 screens (menus) inside a wide frame: centred, pillarboxed, inside the letterboxed wide area.
    p=centered_placement(2560,720,2560);CHECK(p.x==640 && p.y==0 && p.width==1280 && p.height==720);
    p=centered_placement(3440,1440,1720);CHECK(p.x==440 && p.y==0 && p.width==2560 && p.height==1440);
    p=centered_placement(1920,1080,1280);CHECK(p.x==0 && p.width==1920 && p.height==1080);
    CHECK((1280u|centered_view)&centered_view && ((1280u|centered_view)&~centered_view)==1280);
    bool rejected=false;try{(void)output_scale(2560,100,8194);}catch(const std::runtime_error&){rejected=true;}CHECK(rejected);
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
