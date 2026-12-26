// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/surface.h"
#include "live/device.h"
#include "live/tap.h"
#include "live/state.h"
#include "live_l4_fixture.h"
#include "live/l4.h"
#include "shaders/dxc.h"
#include <iostream>
#include <map>
#include <fstream>
#include <iterator>
#include <wincodec.h>
#include <wrl/client.h>

using namespace core::live;
namespace c=core::capture;
#define CHECK(x) require(bool(x),#x)
template<class F> void rejects(F f){bool rejected=false;try{f();}catch(const std::exception&){rejected=true;}CHECK(rejected);}
void put(std::span<std::byte> bytes,uint32_t at,uint32_t word){word=__builtin_bswap32(word);std::memcpy(bytes.data()+at,&word,4);}
std::array<std::byte,48> surface(uint32_t format=0,uint32_t width=4,uint32_t height=4,uint32_t base=0,uint32_t mode=0,bool depth=false) {
    std::array<std::byte,48> h{};const auto edge=mode==2?40u:80u,pitch=(width+edge-1)/edge*edge,alignment=mode==2?16u:32u;
    put(h,0,0x80100004);put(h,4,1);put(h,24,pitch|(mode<<16)|(((width+alignment-1)&~(alignment-1))<<18));put(h,28,base|(format<<16));
    put(h,36,((width-1)<<18)|((height-1)<<3));put(h,40,depth?23:format==7?32:format==6?27:6);
    put(h,44,((width*(mode==2?2:1)+79)/80)*((height*(mode?2:1)+15)/16)*5120*(format==5 || format==7 || format==15?2:1));return h;
}
FetchWords fetch(uint32_t code=6,uint32_t width=4,uint32_t height=4,bool tiled=false,uint32_t endian=0) {
    return {2u|(1u<<22)|(tiled?0x80000000u:0),0x20000u|code|(endian<<6),(width-1)|((height-1)<<13),0x688u<<1,0,1u<<9};
}
const std::array<FetchWords,3> race_mips{{
    {0x82000002,0x0C1F9086,0x001FE0FF,0x00280C14,0x143,0x0C239A00},
    {0x82000002,0x0C1E3052,0x001FE0FF,0x00280D10,0x143,0x0C1EBA00},
    {0x81000002,0x0C1F3052,0x0007E03F,0x00280D10,0x0C3,0x0C1F5A00}}};
float value(std::span<const std::byte> b,size_t at=0){float f;std::memcpy(&f,b.data()+at,4);return f;}
std::vector<uint8_t> shader(bool vertex,bool sampled=false) {
    std::vector<uint8_t> b(512+(vertex || sampled?36:24));auto bytes=std::as_writable_bytes(std::span(b));
    const auto w=[&](uint32_t at,uint32_t v){put(bytes,at,v);};
    w(0,0x102a1100|uint32_t(vertex));w(4,512);w(8,uint32_t(b.size()-512));w(16,128);w(24,36);w(40,uint32_t(b.size()-512));w(64,1);
    w(128,160);w(132,28);w(136,28);w(144,vertex?0:1);w(148,32);
    if(!vertex){w(164,80);w(168,(sampled?3u:2u)<<16);w(172,1u<<16);w(176,120);b[212]='s';}
    w(512,vertex || sampled?0x12001:0x1001);w(516,0x2000);
    if(vertex){w(524,(31u<<20)|(2u<<25));w(528,(57u<<16)|0xA88);w(532,3);w(536,0xF803E);w(544,0xE0000000);}
    // r0 initially holds pixel coordinates; r1=0 plus a two-texel offset samples the drawn interior.
    else if(sampled){w(524,0x10080021);w(528,0x0F1FF688);w(532,0x844000);w(536,0xF8000);w(544,0xE2000000);} // MAX r0,r0 preserves the fetched value.
    else {w(524,0xF8000);w(532,0);}return b;
}
void helpers() {
    for(size_t fixture=0;fixture<race_mips.size();++fixture) {
        const auto f=texture_fetch(race_mips[fixture]);const auto levels=texture_mips(f);CHECK(levels);
        const std::array<uint32_t,6> offsets=fixture==0?std::array<uint32_t,6>{0,0,0x10000,0x14000,0x15000,0x15000}:
            std::array<uint32_t,6>{0,0,0x2000,0x4000,0x6000,0x6000};
        CHECK(levels->size()==(fixture==2?4u:6u));
        for(size_t level=0;level<levels->size();++level) {
            const auto& mip=(*levels)[level];
            CHECK(mip.range.address==(level?f.mip+(fixture==2?(level==1?0u:0x2000u):offsets[level]):f.base));
            CHECK(mip.layout.width==(f.width>>level) && mip.layout.height==(f.height>>level));
            CHECK(mip.layout.format==levels->front().layout.format);
        }
        const auto& tail=(*levels)[levels->size()-2].layout;const auto& last=levels->back().layout;
        CHECK(tail.origin_x==(fixture==0?16u:4u) && last.origin_x==(fixture==0?8u:2u));
    }
    for(auto code:{6u,18u,19u,20u})for(bool tiled:{false,true}) {
        auto f=texture_fetch(fetch(code,8,8,tiled,1));f.packed=true;f.max_mip=15;
        const auto levels=texture_mips(f);CHECK(levels && levels->size()==4);
        for(const auto& mip:*levels)CHECK(mip.range.address==f.base);
        CHECK((*levels)[1].layout.origin_x==(code==6?8u:2u) && levels->back().layout.origin_y==(code==6?4u:1u));
        CHECK(!levels->back().layout.decode_bc && levels->back().layout.format==levels->front().layout.format);
        auto same=f;same.mip=same.base;same.min_mip=1;CHECK(texture_mips(same)->back().range.address==same.base);
    }
    for(auto size:{std::pair{128u,16u},std::pair{16u,128u}}) {
        auto f=texture_fetch(fetch(6,size.first,size.second));f.packed=true;f.max_mip=3;
        const auto levels=texture_mips(f);CHECK(levels && levels->size()==4);
        const auto& last=levels->back().layout;
        CHECK(last.origin_x==(size.first>size.second?64u:0u) && last.origin_y==(size.first>size.second?0u:64u));
        CHECK(last.pitch_blocks==levels->front().layout.pitch_blocks);
    }
    {
        auto f=texture_fetch(fetch(18,3,2));f.mip=0x30000;f.max_mip=1;const auto levels=texture_mips(f);CHECK(levels && levels->size()==2);
        CHECK(levels->front().layout.decode_bc && levels->back().layout.decode_bc && levels->back().layout.format==DXGI_FORMAT_R8G8B8A8_UNORM);
    }
    {
        auto f=texture_fetch(fetch(6,100,60));f.mip=0x30000;f.max_mip=1;
        const auto levels=texture_mips(f);CHECK(levels && (*levels)[1].layout.width==50 && (*levels)[1].layout.height==30 && (*levels)[1].layout.pitch_blocks==64);
        f.max_mip=15;const auto full=texture_mips(f);CHECK(full && full->size()==7 && (*full)[2].range.address==0x32000);
        f.mip=0;CHECK(texture_mips(f)->size()==1);
        f.mip=0x1FFFF000;const char* reason=nullptr;CHECK(!texture_mips(f,&reason) && std::string_view(reason)=="address_extent");
    }
    const auto sampled_shader=sfr::shaders::translate_hlsl(shader(false,true),{9});
    CHECK(sampled_shader.source.find("float2(r1.x, r1.y)")!=std::string::npos &&
        sampled_shader.source.find("float2(2, 2) / sfrTextureSize")!=std::string::npos);
    auto a=surface(),b=a;put(b,4,9);put(b,36,be_word(b,36)|7);CHECK(surface_key(a,false)==surface_key(b,false));
    put(b,28,4);CHECK(surface_key(a,false)!=surface_key(b,false));
    for(auto type:{4u,0x00100004u,0x80100004u}) {
        b=a;put(b,0,type);CHECK(surface_key(a,false)==surface_key(b,false));
    }
    // Original caller-placed shadow depth: 800-pixel pitch, 480 EDRAM tiles, preserved low extent bits.
    auto shadow=surface(1,768,768,480,0,true);put(shadow,0,0x00100004);put(shadow,20,0xFFFF0000);
    put(shadow,24,0x0C000320);put(shadow,36,be_word(shadow,36)|7);put(shadow,40,0x1A220197);
    const auto shadow_key=surface_key(shadow,true);
    CHECK(shadow_key.base==480 && shadow_key.length==0x258000 && shadow_key.pitch==800 && shadow_key.samples==1);
    CHECK(shadow_key.width==768 && shadow_key.height==768 && surface_format(shadow_key)==DXGI_FORMAT_D32_FLOAT_S8X24_UINT);
    for(auto mode:{0u,1u,2u}) {
        const auto key=surface_key(surface(0,440,720,0,mode),false);CHECK(key.samples==(1u<<mode));
        CHECK(surface_pitch_tiles(key)==(mode==2?11:6));
    }
    b=a;put(b,28,3u<<20);put(b,40,0x18280186);CHECK(same_surface_storage(surface_key(a,false),surface_key(b,false)));
    CHECK(surface_pitch_tiles(surface_key(surface(7,80,16),false))==2);
    rejects([&]{auto h=a;put(h,44,7);surface_key(h,false);});
    rejects([&]{auto h=a;put(h,28,2048);surface_key(h,false);});
    rejects([&]{auto h=a;put(h,0,0x40100004);surface_key(h,false);});
    rejects([&]{auto h=a;put(h,28,9u<<16);surface_key(h,false);});
    for(uint32_t n:{0u,1u,0xFFFFFu,0x100000u,0xD12345u,0xF00000u,0xFFFFFFu})CHECK(float_depth24(depth24_float(n))==n);
    CHECK(depth24_float(0xF00000)==1 && float_depth24(2)==0xFFFFFF && float_depth24(-1)==0);
    const auto clip=intersect({-2,1,7,9},{0,0,4,4});CHECK(clip.left==0 && clip.top==1 && clip.right==4 && clip.bottom==4);
    CHECK(resolve_format(27)==DXGI_FORMAT_R16_FLOAT && resolve_format(32)==DXGI_FORMAT_R16G16B16A16_FLOAT);
    auto header=fetch(27,64,64,true,2);header[1]=(header[1]&4095)|0xE001F000;
    const auto destination=resolve_fetch(header);auto sampled=fetch(30,64,64,true,2);
    sampled[0]|=3u<<10;sampled[3]=(0xA00u<<1)|(1u<<19)|(3u<<13);sampled[4]=4u<<6;
    CHECK(destination.base==0x20000 && resolve_texture_matches(destination,texture_fetch(sampled)));
    sampled[5]|=2048;CHECK(resolve_texture_matches(destination,texture_fetch(sampled))); // No packed tail at 64x64.
    sampled[1]+=4096;CHECK(!resolve_texture_matches(destination,texture_fetch(sampled)));sampled[1]-=4096;
    sampled[0]^=0x80000000u;CHECK(!resolve_texture_matches(destination,texture_fetch(sampled)));sampled[0]^=0x80000000u;
    sampled[2]^=1;CHECK(!resolve_texture_matches(destination,texture_fetch(sampled)));
    CHECK(!resolve_texture_matches(texture_fetch(fetch(22)),texture_fetch(fetch(23))));
    auto packed_fetch=texture_fetch(fetch(27));packed_fetch.packed=true;
    CHECK(!resolve_texture_matches(packed_fetch,texture_fetch(fetch(30))));
    // Dump draw 787: signed half RGBA, integer number-format bit, 8-in-16, exponent zero.
    const auto scene_fetch=texture_fetch({0x87004954,0x14446060,0x0059E36F,0x00080D11,1,0x200});
    CHECK(scene_fetch.signs==0x55 && scene_fetch.integer && scene_fetch.endian==1 && !scene_fetch.exponent);
    CHECK(texture_layout(scene_fetch) && resolve_texture_matches(scene_fetch,scene_fetch));
    for(uint32_t code=27;code<=32;++code) {
        auto floating=texture_fetch(fetch(code));floating.signs=0x55;floating.integer=true;
        for(int32_t exponent:{-1,0,3})for(bool integer:{false,true}) {
            floating.exponent=exponent;floating.integer=integer;
            CHECK(texture_layout(floating) && resolve_texture_matches(texture_fetch(fetch(code)),floating));
        }
        if(code<30)CHECK(resolve_texture_matches(floating,texture_fetch(fetch(code+3))));
        for(uint32_t mode:{2u,3u}){floating.signs=mode;CHECK(!texture_layout(floating) && !resolve_texture_matches(floating,floating));}
    }
    auto normalized=texture_fetch(fetch(6));normalized.signs=0x55;
    CHECK(!texture_layout(normalized) && !resolve_texture_matches(normalized,normalized));
    const char* reason=nullptr;CHECK(!texture_layout(normalized,&reason) && std::string_view(reason)=="signs");
    normalized.signs=0;normalized.integer=true;CHECK(!texture_layout(normalized,&reason) && std::string_view(reason)=="num_format");
    normalized.integer=false;normalized.swizzle=6;CHECK(!texture_layout(normalized,&reason) && std::string_view(reason)=="swizzle");
    normalized.swizzle=0x688;normalized.exponent=-1;CHECK(texture_layout(normalized,&reason) && !reason);
    // Exact frame-9000 HUD fetch: type 0, linear BC3, 512x512, 2048-byte block-row stride.
    const auto hud=texture_fetch({0x04004800,0x11A67054,0x003FE1FF,0x00280D10,3,0x200});
    const auto hud_layout=texture_layout(hud);CHECK(hud.type==0 && !hud.tiled && !hud.packed && hud.endian==1);
    CHECK(hud_layout && hud_layout->pitch_blocks==128 && hud_layout->guest_bytes==262144);
    auto strided=texture_fetch(fetch(20,12,8));const auto strided_layout=texture_layout(strided);CHECK(strided_layout && strided_layout->guest_bytes==304);
    std::vector<std::byte> atlas(strided_layout->guest_bytes);atlas[256]=std::byte{0xA7};
    CHECK(texture_pixels(atlas,*strided_layout,0)[48]==std::byte{0xA7});
    CHECK((format_mapping(4,0x688)&4095)==0x00A && (format_mapping(4,0xA0A)&4095)==0xA88);
    for(auto code:{4u,6u,23u,27u,32u})for(bool tiled:{false,true})for(uint32_t endian=0;endian<4;++endian) {
        auto f=texture_fetch(fetch(code,4,4,tiled,endian));if(code==23)f.integer=true;
        const auto l=texture_layout(f);CHECK(l);std::vector<std::byte> raw(l->guest_bytes);
        const auto texel=[&](uint32_t x,uint32_t y){return tiled?tiled_offset(x,y,l->pitch_blocks,l->block_bytes):(y*l->pitch_blocks+x)*l->block_bytes;};
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x) {
            auto* p=raw.data()+texel(x,y);
            if(code==4){const uint16_t n=0x7BEF;std::memcpy(p,&n,2);}
            else if(code==23){const uint32_t n=0xD123455A;std::memcpy(p,&n,4);}
            else for(unsigned i=0;i<l->block_bytes;++i)p[i]=std::byte((x+y+i)*7);
        }
        texture_endian(raw,endian);const auto pixels=texture_pixels(raw,*l,endian);
        std::vector<std::byte> stencil;if(code==23)stencil.assign(16,std::byte{0x5A});
        CHECK(texture_guest(pixels,*l,endian,1,1,raw,stencil)==raw);
    }
    // Asymmetric primary words pin the Xenos low-R / host high-R boundary independently of round trips.
    for(uint32_t endian=0;endian<4;++endian) {
        auto primary=texture_fetch(fetch(4,2,1,true,endian));const auto layout=texture_layout(primary);CHECK(layout);
        std::vector<std::byte> raw(layout->guest_bytes);const uint16_t red=0x001F,blue=0xF800;
        std::memcpy(raw.data()+tiled_offset(0,0,layout->pitch_blocks,2),&red,2);
        std::memcpy(raw.data()+tiled_offset(1,0,layout->pitch_blocks,2),&blue,2);texture_endian(raw,endian);
        const auto pixels=texture_pixels(raw,*layout,endian);
        CHECK(value(pixels)==0 && value(pixels,8)==1 && value(pixels,16)==1 && value(pixels,24)==0);
        CHECK(texture_guest(pixels,*layout,endian,1,1,raw)==raw);
    }
    // A host gradient distinguishes the legacy first replica from a centre sample at integer scales.
    for(uint32_t sx=1;sx<=4;++sx)for(uint32_t sy=1;sy<=4;++sy) {
        const auto layout=texture_layout(texture_fetch(fetch(6)));CHECK(layout);
        std::vector<std::byte> host(4*sx*4*sy*4),previous(layout->guest_bytes);
        for(uint32_t y=0;y<4*sy;++y)for(uint32_t x=0;x<4*sx;++x)host[(y*4*sx+x)*4]=std::byte(x+16*y);
        const auto guest=texture_guest(host,*layout,0,sx,sy,previous);
        const auto pixels=texture_pixels(guest,*layout,0);
        for(uint32_t y=0;y<4;++y)for(uint32_t x=0;x<4;++x)CHECK(pixels[(y*4+x)*4]==std::byte(x*sx+16*y*sy));
    }
    auto f=texture_fetch(fetch(12,2,1));auto l=texture_layout(f);CHECK(l);std::vector<std::byte> yuv(l->guest_bytes);
    yuv[0]=std::byte{10};yuv[1]=std::byte{20};yuv[2]=std::byte{30};yuv[3]=std::byte{40};
    const std::vector<std::byte> expected{std::byte{30},std::byte{20},std::byte{10},std::byte{10},std::byte{30},std::byte{40},std::byte{10},std::byte{10}};
    for(uint32_t endian=0;endian<4;++endian){auto raw=yuv;texture_endian(raw,endian);CHECK(texture_pixels(raw,*l,endian)==expected);}
}
struct Stream {
    std::vector<c::Command> commands;std::vector<std::byte> bytes;
    void push(c::Op op,uint32_t address,uint64_t value,std::span<const std::byte> data) {
        commands.push_back({op,uint32_t(bytes.size()),uint32_t(data.size()),address,value});bytes.insert(bytes.end(),data.begin(),data.end());
    }
    template<class T> void push(c::Op op,const T& value){push(op,0,0,std::as_bytes(std::span(&value,1)));}
    void send(Device& device){device.record({commands,bytes});commands.clear();bytes.clear();}
};
struct Fixture {
    Options options;
    std::map<uint32_t,std::vector<std::byte>> memory;
    std::array<std::byte,0x5E8C> shadow{};
    std::map<uint32_t,std::array<std::byte,48>> headers;
    std::unique_ptr<Device> device;
    Stream stream;
    uint64_t frame=0,generation=0;
    uint32_t unavailable_address=0;
    bool quad_uploaded=false,read_unavailable=false;
    explicit Fixture(std::string tap={},uint32_t scale_x=2):Fixture(std::move(tap),Scale(scale_x),Scale(scale_x/2)) {}
    Fixture(std::string tap,Scale scale_x,Scale scale_y,uint32_t anisotropy=0,uint32_t shadow_scale=0) {
        options.window=options.vsync=false;options.warp=true;options.debug=0;options.width=64;options.height=36;options.anisotropy=anisotropy;options.shadow_scale=shadow_scale;
        options.tap=std::move(tap);
        options.scale_x=scale_x;options.scale_y=scale_y;
        options.texture_reader=[&](uint32_t base,uint32_t length){if(read_unavailable || (unavailable_address && base==unavailable_address))throw TextureReadUnavailable("fixture unavailable");auto& b=memory[base];if(b.size()<length)b.resize(length);return std::vector<std::byte>(b.begin(),b.begin()+length);};
        options.texture_writer=[&](uint32_t base,uint64_t,std::span<const std::byte> bytes){memory[base]={bytes.begin(),bytes.end()};};
        device=std::make_unique<Device>(options);
        put(shadow,12832,std::bit_cast<uint32_t>(4.0f));put(shadow,12836,std::bit_cast<uint32_t>(4.0f));put(shadow,12844,std::bit_cast<uint32_t>(1.0f));
    }
    void snapshot() {
        stream.push(c::Op::device,0,0x71600000,shadow);for(auto& [handle,h]:headers)stream.push(c::Op::bytes,handle,0,h);
        if(generation){struct Life {uint32_t address,length;uint64_t generation;} life{0x20000,1u<<20,generation};stream.push(c::Op::lifetime,life);}
    }
    void bind(uint32_t handle,std::array<std::byte,48> header,bool depth=false) {
        headers[handle]=header;put(shadow,depth?12632:12616,handle);snapshot();
    }
    void clear(uint32_t flags,uint32_t color,float depth=0.25f,uint32_t stencil=0x5A,const Rect* rect=nullptr) {
        snapshot();if(rect){std::array<std::byte,16> bytes{};put(bytes,0,uint32_t(rect->left));put(bytes,4,uint32_t(rect->top));put(bytes,8,uint32_t(rect->right));put(bytes,12,uint32_t(rect->bottom));stream.push(c::Op::bytes,0xA000,0,bytes);}
        stream.push(c::Op::clear,c::payload::Clear{{},0x71600000,rect?1u:0u,rect?0xA000u:0u,flags,color,stencil,std::bit_cast<uint64_t>(double(depth))});stream.send(*device);
    }
    FetchWords resolve(uint32_t code,uint32_t flags=0,uint32_t width=4,uint32_t height=4,const Rect* rect=nullptr,int32_t x=0,int32_t y=0,uint32_t swizzle=0x688) {
        auto words=fetch(code,width,height,true,code==4 || (code>=27 && code<=32)?1:2);words[3]=swizzle<<1;snapshot();std::array<std::byte,52> header{};
        words[1]=(words[1]&4095)|0xE001F000;for(unsigned i=0;i<6;++i)put(header,28+i*4,words[i]);stream.push(c::Op::bytes,0xB000,0,header);
        c::payload::Resolve r{};r.args[1]=flags;r.args[3]=0xB000;
        if(rect){std::array<std::byte,16> bytes{};put(bytes,0,uint32_t(rect->left));put(bytes,4,uint32_t(rect->top));put(bytes,8,uint32_t(rect->right));put(bytes,12,uint32_t(rect->bottom));stream.push(c::Op::bytes,0xA000,0,bytes);r.args[2]=0xA000;}
        if(x || y){std::array<std::byte,8> point{};put(point,0,uint32_t(x));put(point,4,uint32_t(y));stream.push(c::Op::bytes,0xA100,0,point);r.args[4]=0xA100;}
        stream.push(c::Op::resolve,r);stream.send(*device);words[1]=(words[1]&4095)|0x20000;return words;
    }
    std::vector<std::byte> pixels(const FetchWords& words) {
        auto f=texture_fetch(words);const auto layout=texture_layout(f);CHECK(layout);device->readback_memory(0x20000,layout->guest_bytes);
        auto pixels=texture_pixels(memory[0x20000],*layout,f.endian);FixtureCapture::bytes(pixels);return pixels;
    }
    Timing finish(){device->end_frame(++frame);device->drain();auto times=device->poll();CHECK(times.size()==1);return times[0];}
    void draw(float color,const FetchWords* sampled=nullptr) {
        for(bool vertex:{true,false}) {
            const auto raw=shader(vertex,!vertex && sampled);c::payload::Event e{};e.site.pc=vertex?0x824ED770:0x824ED588;e.result=vertex?0x1000:0x2000;e.shader_size=uint32_t(raw.size());
            std::vector<std::byte> payload(sizeof(e)+raw.size());std::memcpy(payload.data(),&e,sizeof(e));std::memcpy(payload.data()+sizeof(e),raw.data(),raw.size());stream.push(c::Op::observer,0,0,payload);
        }
        put(shadow,12872,0x1000);put(shadow,12868,0x2000);put(shadow,12036,15);put(shadow,0x2938,0x10001);put(shadow,10572,0x43F);
        put(shadow,1152+95*8,0x10003);put(shadow,1156+95*8,48|2);
        for(unsigned i=0;i<4;++i)put(shadow,6016+i*4,std::bit_cast<uint32_t>(color));
        if(sampled)for(unsigned i=0;i<6;++i)put(shadow,0x480+i*4,(*sampled)[i]);
        snapshot();const std::array<float,12> quad{-1,-1,.25f,1,-1,.25f,-1,1,.25f,1,1,.25f};
        // Rewriting even unrelated vertices invalidates slot generations; keep this static quad resident.
        if(!quad_uploaded){auto bytes=std::as_bytes(std::span(quad));std::vector<std::byte> be(bytes.begin(),bytes.end());swap_endian(be,4);stream.push(c::Op::bytes,0x10000,5,be);quad_uploaded=true;}
        stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,6,0,4,0,0,0,0,0});stream.send(*device);
    }
};
void extent(Fixture& f,uint32_t width,uint32_t height){put(f.shadow,12832,std::bit_cast<uint32_t>(float(width)));put(f.shadow,12836,std::bit_cast<uint32_t>(float(height)));}
// CORE_SHADOW_SCALE: the guest bytes of the game's shadow pass and of its EDRAM aliases. The 880x720 color spans tiles
// 0..495 and the 768x768 depth 480..960, so resolving either reads the other's tiles across the two scales.
std::array<std::vector<std::byte>,4> shadow_bytes(Scale sx,Scale sy,uint32_t shadow) {
    std::array<std::vector<std::byte>,4> out;
    const auto color_768=surface(0,768,768),depth_768=surface(1,768,768,480,0,true),color_880=surface(0,880,720);
    {
        Fixture f({},sx,sy,0,shadow);f.bind(0x9000,color_768);f.bind(0x9200,depth_768,true);extent(f,768,768);f.clear(0x31,0xFF0000FF,0.75f,0xA7);
        put(f.shadow,0x2F00,1);put(f.shadow,12852,100);put(f.shadow,12856,200);put(f.shadow,12860,356);put(f.shadow,12864,456);
        put(f.shadow,10548,0x76);f.draw(0.5f);put(f.shadow,0x2F00,0);put(f.shadow,10548,0);
        auto p=f.pixels(f.resolve(23,0x14,768,768));out[0]=f.memory[0x20000];
        CHECK(value(p,(300*768+100)*4)==0.25f && value(p,(455*768+355)*4)==0.25f && value(p,(199*768+200)*4)==0.75f && value(p,(300*768+356)*4)==0.75f);
        f.stream.push(c::Op::mapping,0,2,{});p=f.pixels(f.resolve(6,0,768,768));out[1]=f.memory[0x20000];
        CHECK(p[(300*768+100)*4+1]==std::byte{255} && p[(199*768+200)*4+1]==std::byte{} && p[(199*768+200)*4+2]==std::byte{255});
        const auto t=f.finish();CHECK(t.draws_submitted==1 && !t.targets.reinterpret_copies && !t.targets.unknown_resolve_recipes);
    }
    const Rect mark{0,0,40,8};
    {
        Fixture f({},sx,sy,0,shadow);f.bind(0x9000,color_880);extent(f,880,720);f.clear(1,0xFF112233);
        f.bind(0x9200,depth_768,true);f.clear(0x30,0,0.25f,0xA7);f.clear(0x30,0,0.75f,0x5B,&mark);
        const auto p=f.pixels(f.resolve(6,0,880,720));out[2]=f.memory[0x20000];
        CHECK(p[0]==std::byte{0x11} && p[1]==std::byte{0x22} && p[2]==std::byte{0x33});
        // The last row's start comes from the depth's tiles: its stencil is the first byte.
        CHECK(p[719*880*4]==std::byte{0xA7} || p[719*880*4]==std::byte{0x5B});
        const auto t=f.finish();CHECK(t.targets.reinterpret_copies==2 && !t.targets.unknown_resolve_recipes);
    }
    {
        Fixture f({},sx,sy,0,shadow);f.bind(0x9000,color_880);f.bind(0x9200,depth_768,true);extent(f,880,720);
        f.clear(0x30,0,0.25f,0xA7);f.clear(0x30,0,0.75f,0x5B,&mark);f.clear(1,0xD0A70000);
        const auto p=f.pixels(f.resolve(23,0x14,768,768));out[3]=f.memory[0x20000];
        CHECK(value(p,(700*768+700)*4)==0.25f);
        const auto t=f.finish();CHECK(t.targets.reinterpret_copies==2 && !t.targets.unknown_resolve_recipes);
    }
    return out;
}
// The slope bias at the middle of a tilted quad, which must not depend on the scale it rasterizes at.
float shadow_slope(Scale sx,Scale sy,uint32_t shadow) {
    Fixture f({},sx,sy,0,shadow);f.bind(0x9000,surface(0,768,768));f.bind(0x9200,surface(1,768,768,480,0,true),true);extent(f,768,768);f.clear(0x31,0,1.0f,0);
    const std::array<float,12> quad{-1,-1,.25f,1,-1,.75f,-1,1,.25f,1,1,.75f};auto bytes=std::as_bytes(std::span(quad));std::vector<std::byte> be(bytes.begin(),bytes.end());swap_endian(be,4);
    f.stream.push(c::Op::bytes,0x10000,5,be);f.quad_uploaded=true;
    put(f.shadow,10548,0x76);put(f.shadow,10568,0x800);put(f.shadow,10832,std::bit_cast<uint32_t>(1600.0f));f.draw(0.5f);
    const auto p=f.pixels(f.resolve(23,0x14,768,768));f.finish();return value(p,(384*768+384)*4);
}
void shadow_sizes(const std::filesystem::path& root) {
    const auto baseline=shadow_bytes(Scale(1),Scale(1),0);const auto slope=shadow_slope(Scale(1),Scale(1),0);
    CHECK(slope>0.55f); // 100 guest pixels' worth of the quad's slope above its 0.5.
    const std::array renders{std::pair{Scale(1),Scale(1)},std::pair{Scale(2),Scale(1)},std::pair{Scale(3,2),Scale(3,2)},std::pair{Scale(3),Scale(3,2)}};
    for(const auto [sx,sy]:renders)for(uint32_t shadow:{0u,1u,2u,4u}) {
        CHECK(shadow_bytes(sx,sy,shadow)==baseline);
        // Follow keeps an unequal axes' larger factor, as it always has; a chosen multiple is square.
        if(shadow || sx==sy)CHECK(std::abs(shadow_slope(sx,sy,shadow)-slope)<0.002f);
    }
    {
        // A mix has no one scale: it must still draw, and it says so once in the log.
        Fixture f({},Scale(2),Scale(1),0,1);f.bind(0x9000,surface(0,880,720));f.bind(0x9200,surface(1,768,768,480,0,true),true);extent(f,880,720);
        put(f.shadow,10548,0x76);f.draw(0.5f);f.draw(0.5f);CHECK(f.finish().draws_submitted==2);
    }
    // Host extents: only the shadow surface leaves Render Size, and a replay rebuilds it from the tap.
    const auto dumped=[&](const std::filesystem::path& directory) {
        _putenv_s("CORE_FRAME_DUMP",(directory.string()+",1").c_str());_putenv_s("CORE_LIVE_DUMP_RESOLVES","1");
    };
    const auto read=[](const auto& path){std::ifstream file(path,std::ios::binary);CHECK(file.is_open());return std::vector<char>{std::istreambuf_iterator<char>(file),{}};};
    const auto names=[](const std::filesystem::path& directory,std::string_view extent) {
        size_t count=0;for(const auto& entry:std::filesystem::directory_iterator(directory))count+=entry.path().filename().string().find(extent)!=std::string::npos;return count;
    };
    for(const auto [shadow,host]:{std::pair{0u,"768x768-host-1152x1152"},std::pair{1u,"768x768-host-768x768"},std::pair{2u,"768x768-host-1536x1536"},std::pair{4u,"768x768-host-3072x3072"}}) {
        const auto base=root/("shadow-"+std::to_string(shadow));dumped(base/"direct");
        {
            Fixture f((base/"tap").string()+",1",Scale(3,2),Scale(3,2),0,shadow);f.bind(0x9000,surface(0,880,720));extent(f,880,720);f.clear(1,0xFF112233);f.pixels(f.resolve(6,0,880,720));
            f.stream.push(c::Op::mapping,0,2,{});f.bind(0x9000,surface(0,768,768));f.bind(0x9200,surface(1,768,768,480,0,true),true);extent(f,768,768);f.clear(0x31,0xFF0000FF,0.75f,0xA7);
            f.pixels(f.resolve(23,0x14,768,768));f.finish();
        }
        CHECK(names(base/"direct",host)>=2 && names(base/"direct","880x720-host-1320x1080")>=2);
        dumped(base/"replay");CHECK(replay_live(base/"tap/stream.livetap",base/"replayed")==1);
        size_t files=0;for(const auto& entry:std::filesystem::directory_iterator(base/"direct")){CHECK(read(entry.path())==read(base/"replay"/entry.path().filename()));++files;}
        CHECK(files);
    }
    _putenv_s("CORE_LIVE_DUMP_RESOLVES","");_putenv_s("CORE_FRAME_DUMP","");
}
void warp(bool render_sizes_only=false) {
    struct Files {
        std::filesystem::path root=std::filesystem::temp_directory_path()/("live-l3-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
        Files(){CHECK(std::filesystem::create_directory(root));_putenv_s("CORE_PSO_MANIFEST",(root/"manifest").string().c_str());_putenv_s("CORE_SHADER_CACHE",(root/"shaders.cache").string().c_str());}
        ~Files(){_putenv_s("CORE_PSO_MANIFEST","");_putenv_s("CORE_SHADER_CACHE","");_putenv_s("CORE_LIVE_DUMP_RESOLVES","");_putenv_s("CORE_FRAME_DUMP","");std::error_code error;std::filesystem::remove_all(root,error);}
    } files;
    if(render_sizes_only) {
        const std::array scales{std::pair{Scale(1),Scale(1)},std::pair{Scale(2),Scale(1)},std::pair{Scale(4),Scale(2)},
            std::pair{Scale(3,2),Scale(3,2)},std::pair{Scale(3),Scale(3,2)},std::pair{Scale(1,2),Scale(3,4)}};
        size_t completed=0;
        for(size_t i=0;i<scales.size();++i) {
            const auto [sx,sy]=scales[i];const auto root=files.root/std::to_string(i);
            Fixture f((root/"tap").string()+",1",sx,sy);
            Clear native;native.flags=0x31;native.clip={0,0,1280,720};native.depth=1;f.device->clear(native);
            f.bind(0x9000,surface(0,16,16));put(f.shadow,12832,std::bit_cast<uint32_t>(16.0f));put(f.shadow,12836,std::bit_cast<uint32_t>(16.0f));
            f.clear(1,0xFF0000FF);
            put(f.shadow,12824,std::bit_cast<uint32_t>(2.0f));put(f.shadow,12828,std::bit_cast<uint32_t>(2.0f));
            put(f.shadow,12832,std::bit_cast<uint32_t>(12.0f));put(f.shadow,12836,std::bit_cast<uint32_t>(12.0f));
            put(f.shadow,0x2F00,1);put(f.shadow,12852,4);put(f.shadow,12856,2);put(f.shadow,12860,12);put(f.shadow,12864,14);
            f.draw(0.5f);const Rect middle{6,4,10,12};f.clear(1,0xFF00FF00,0.25f,0,&middle);
            auto pixels=f.pixels(f.resolve(6,0,16,16));
            const auto pixel=[&](uint32_t x,uint32_t y,std::array<std::byte,4> expected) {
                CHECK(std::equal(expected.begin(),expected.end(),pixels.begin()+(y*16+x)*4));
            };
            pixel(0,0,{std::byte{},std::byte{},std::byte{255},std::byte{255}});
            pixel(5,8,{std::byte{255},std::byte{255},std::byte{255},std::byte{255}});
            pixel(8,8,{std::byte{},std::byte{255},std::byte{},std::byte{255}});
            pixel(15,15,{std::byte{},std::byte{},std::byte{255},std::byte{255}});
            // Present the scene so the tap comparison checks both native and output pixels.
            f.snapshot();c::payload::Resolve present{};present.args[3]=0x71702000;f.stream.push(c::Op::resolve,present);f.stream.send(*f.device);
            f.bind(0x9200,surface(1,16,16,128,0,true),true);
            put(f.shadow,12824,0);put(f.shadow,12828,0);put(f.shadow,12832,std::bit_cast<uint32_t>(16.0f));put(f.shadow,12836,std::bit_cast<uint32_t>(16.0f));put(f.shadow,0x2F00,0);
            f.clear(0x30,0,0.25f,0xA7);f.clear(0x30,0,0.75f,0x5B,&middle);
            // Release the color resolve allocation before reusing its guest destination for depth.
            f.stream.push(c::Op::mapping,0,1,{});f.snapshot();f.stream.send(*f.device);
            const auto depth=f.resolve(23,0x14,16,16);pixels=f.pixels(depth);
            CHECK(value(pixels)==0.25f && value(pixels,(8*16+8)*4)==0.75f);
            auto raw=f.memory[0x20000];texture_endian(raw,2);const auto layout=texture_layout(texture_fetch(depth));CHECK(layout);
            CHECK(raw[tiled_offset(0,0,layout->pitch_blocks,4)]==std::byte{0xA7});
            CHECK(raw[tiled_offset(8,8,layout->pitch_blocks,4)]==std::byte{0x5B});
            // Matching-format resolves exercise CopyTextureRegion and fractional offset phases.
            f.stream.push(c::Op::mapping,0,2,{});f.bind(0x9000,surface(7,16,16));f.clear(1,0xFFFF0000);
            auto half=f.pixels(f.resolve(32,0,16,16));uint16_t red;std::memcpy(&red,half.data(),2);CHECK(red==0x3C00);
            const Rect shifted{1,1,4,4};f.clear(1,0xFF00FF00);half=f.pixels(f.resolve(32,0,16,16,&shifted));
            uint16_t green;std::memcpy(&green,half.data()+(1*16+1)*8+2,2);CHECK(green==0x3C00);
            f.device->end_frame(++f.frame,0,0,true);f.device->drain();
            const auto timings=f.device->poll();CHECK(timings.size()==1 && timings[0].draws_submitted==1 && !timings[0].targets.unknown_resolve_recipes);
            CHECK(std::filesystem::create_directory(root/"expected"));
            for(bool output:{true,false})for(auto& [frame,image]:f.device->take_dumps(!output)) {
                if(!output)CHECK(image.width==sx.extent(1280) && image.height==sy.extent(720));
                write_png(root/"expected"/(output?"frame-1.png":"frame-1-native.png"),image);
            }
            f.device.reset(); // Release the exclusive shader cache before replay creates another Device.
            CHECK(replay_live(root/"tap/stream.livetap",root/"replayed")==1);
            for(const auto* name:{"frame-1.png","frame-1-native.png"}) {
                const auto read=[](const auto& path){std::ifstream file(path,std::ios::binary);CHECK(file.is_open());return std::vector<char>{std::istreambuf_iterator<char>(file),{}};};
                CHECK(read(root/"expected"/name)==read(root/"replayed"/name));
            }
            ++completed;
        }
        CHECK(completed==scales.size());
        shadow_sizes(files.root);
        const auto old=files.root/"old.livetap";
        {std::ofstream file(old,std::ios::binary);file.write("SFRL2TAP",8);const std::array<uint32_t,3> header{3,sfr::shaders::translator_version,sizeof(c::Command)};file.write(reinterpret_cast<const char*>(header.data()),sizeof(header));}
        bool incompatible=false;try{replay_live(old,files.root/"old");}catch(const std::runtime_error& e){incompatible=std::string_view(e.what())=="incompatible live tap ABI";}CHECK(incompatible);
        return;
    }
    {
        Fixture f;f.bind(0x9000,surface());f.stream.send(*f.device);f.headers.clear();
        // Surface inputs from the previous RecordedBatch must survive its bytes being reset.
        f.draw(0.5f);const auto image=fixture_readback(*f.device,false);CHECK(image.width==2560);
        CHECK(f.finish().draws_submitted==1);
    }
    {
        Fixture f;auto words=fetch();const auto layout=texture_layout(texture_fetch(words));CHECK(layout);
        auto& raw=f.memory[0x20000];raw.resize(layout->guest_bytes);
        put(f.shadow,12616,0x71700000);f.draw(0,&words);
        const auto draw_again=[&] {
            f.snapshot();f.stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,6,0,4,0,0,0,0,0});f.stream.send(*f.device);
        };
        draw_again();auto t=f.finish();CHECK(t.targets.binding_hits==1 && t.draws_submitted==2);
        const std::array<std::byte,4> unrelated{};f.stream.push(c::Op::bytes,0x40000,5,unrelated);draw_again();draw_again();t=f.finish();
        CHECK(t.targets.binding_hits==((l4_config().flags&l4_generation)?2u:1u) && !t.textures.uploads && !t.textures.invalidations);
        // A write over a texture: the same bytes keep the entry after one compare, changed bytes decode again.
        f.stream.push(c::Op::bytes,0x20000,5,raw);draw_again();t=f.finish();
        if(core::live::texture_revalidate_enabled()){
            CHECK(!t.textures.invalidations && !t.textures.uploads && t.texture_work.tex_stale_kept==1 && t.textures.read_bytes==layout->guest_bytes);
            raw[0]=std::byte{0x41};f.stream.push(c::Op::bytes,0x20000,5,raw);draw_again();t=f.finish();
            CHECK(t.textures.invalidations==1 && t.textures.uploads==1 && t.texture_work.tex_stale_changed==1);
            raw[0]=std::byte{0};
        } else CHECK(t.textures.invalidations==1 && t.textures.uploads==1);
        f.stream.push(c::Op::lock,c::payload::Lock{{},0x7000,0x20000,1});draw_again();
        f.stream.push(c::Op::unlock,c::payload::Lock{{},0x7000,0,0});draw_again();t=f.finish();
        CHECK(t.textures.white_substitutions==1 && t.textures.uploads==1 && t.draws_submitted==2);
        // A failed read must retry at the old invalidate point, even within the same frame.
        f.stream.push(c::Op::bytes,0x20000,5,raw);f.read_unavailable=true;draw_again();
        f.read_unavailable=false;f.stream.push(c::Op::bytes,0x40000,5,unrelated);draw_again();t=f.finish();
        CHECK(t.textures.read_failures==1 && t.textures.white_substitutions==1 && t.textures.uploads==1);
        fixture_readback(*f.device,false);
    }
    // CORE_ANISOTROPY at the binding: a guest texture's linear sampler becomes the descriptor a guest 16x request makes.
    for(uint32_t level:{0u,16u}) {
        Fixture f({},Scale(2),Scale(1),level);put(f.shadow,12616,0x71700000);
        auto plain=fetch();plain[3]|=(1u<<19)|(1u<<21);auto asked=plain;asked[3]|=5u<<25;
        f.draw(0,&plain);f.draw(0,&plain);auto t=f.finish();CHECK(t.targets.sampler_writes==1 && t.targets.binding_hits==1);
        f.draw(0,&asked);t=f.finish();CHECK(t.targets.sampler_writes==(level?0u:1u));
    }
    {
        // Point filters keep theirs; the same words change descriptor when a resolve takes the base, and back again.
        Fixture f({},Scale(2),Scale(1),16);f.bind(0x9000,surface());f.clear(1,0xFF804020);
        auto point=fetch(6,4,4,true,2);f.draw(0,&point);auto t=f.finish();CHECK(t.targets.sampler_writes==1);
        auto words=point;words[3]|=(1u<<19)|(1u<<21);auto asked=words;asked[3]|=5u<<25;
        f.draw(0,&words);t=f.finish();CHECK(t.targets.sampler_writes==1); // Guest texture: forced.
        f.draw(0,&asked);t=f.finish();CHECK(!t.targets.sampler_writes);   // Same descriptor as a guest 16x request.
        f.resolve(6);f.draw(0,&words);t=f.finish();CHECK(t.targets.sampler_writes==1 && t.targets.resolve_texture_binds==1); // Resolve source: the plain linear one.
        // A CPU Lock retires the resolve: the guest texture is back, and so is its forced descriptor.
        f.stream.push(c::Op::lock,c::payload::Lock{{},0x7000,0x20000,1});f.stream.push(c::Op::unlock,c::payload::Lock{{},0x7000,0,0});
        f.draw(0,&words);t=f.finish();CHECK(!t.targets.sampler_writes && t.targets.guest_texture_binds==1 && !t.targets.resolve_texture_binds);
    }
    {
        Fixture f;put(f.shadow,12616,0x71700000);f.draw(0.5f);f.finish();
        std::array<std::byte,32> header{};put(header,24,0x30000);put(f.shadow,12612,0x8000);
        const std::array<uint32_t,6> order{0,1,2,2,1,3};std::vector<std::byte> raw32(24),raw16(12);
        for(size_t i=0;i<order.size();++i){put(raw32,uint32_t(i*4),order[i]);raw16[i*2]=std::byte{};raw16[i*2+1]=std::byte(order[i]);}
        const auto draw_indexed=[&] {
            f.snapshot();f.stream.push(c::Op::bytes,0x8000,0,header);
            f.stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,6,0,1,0,0,0});f.stream.send(*f.device);
        };
        put(header,28,uint32_t(raw16.size()));f.stream.push(c::Op::bytes,0x30000,5,raw16);draw_indexed();draw_indexed();
        auto t=f.finish();CHECK(t.draws_submitted==2 && t.performance.index_uploads==1);
        // Upload uint32 indices, then reinterpret the cached range as uint16 without another writer.
        put(header,0,0x80000000);put(header,28,uint32_t(raw32.size()));
        f.stream.push(c::Op::bytes,0x30000,5,raw32);draw_indexed();draw_indexed();t=f.finish();CHECK(t.performance.index_uploads==1);
        put(header,0,0);put(header,28,uint32_t(raw16.size()));draw_indexed();t=f.finish();CHECK(t.performance.index_uploads==1);
        f.stream.push(c::Op::bytes,0x40000,5,std::span(raw16).first(2));draw_indexed();t=f.finish();CHECK(!t.performance.index_uploads);
        f.stream.push(c::Op::bytes,0x30000,5,raw16);draw_indexed();t=f.finish();CHECK(t.performance.index_uploads==1);
        fixture_readback(*f.device,false);
    }
    for(auto words:race_mips) {
        Fixture f;const auto decoded=texture_fetch(words);const auto levels=texture_mips(decoded);CHECK(levels);
        for(size_t level=0;level<levels->size();++level) {
            const auto& mip=(*levels)[level];const auto& l=mip.layout;auto& raw=f.memory[mip.range.address];raw.resize(std::max(raw.size(),size_t(mip.range.length)));
            for(uint32_t y=0;y<l.rows;++y)for(uint32_t x=0;x<(l.width+l.block_edge-1)/l.block_edge;++x) {
                auto* block=raw.data()+tiled_offset(x+l.origin_x,y+l.origin_y,l.pitch_blocks,l.block_bytes);
                if(decoded.format==6){block[level%3]=std::byte{255};block[3]=std::byte{255};}
                else {const uint16_t color=level%3==0?0xF800:level%3==1?0x07E0:0x001F;std::memcpy(block,&color,2);}
            }
        }
        for(auto& [address,raw]:f.memory)texture_endian(raw,decoded.endian);
        put(f.shadow,12616,0x71700000);
        for(uint32_t level=0;level<levels->size();++level) {
            words[4]=(words[4]&~60u)|(level<<2);f.draw(0,&words);f.draw(0,&words);
            const auto image=fixture_readback(*f.device,false);const auto at=(size_t(2)*image.width+4)*4;
            const auto channel=level%3;const auto output=decoded.swizzle==0x60A?channel:2-channel;
            for(uint32_t component=0;component<3;++component)CHECK(image.bgra[at+component]==(component==output?255:0));
            const auto t=f.finish();CHECK(t.textures.uploads==1 && t.targets.binding_hits==1 && !t.textures.base_mip_binds && !t.textures.mip_fallbacks && !t.textures.white_substitutions);
        }
        // Only the tail changes; a cached base must not hide writes, Locks, or unavailable mip reads.
        const auto tail_address=levels->back().range.address;auto& tail=f.memory[tail_address];std::fill(tail.begin(),tail.end(),std::byte{});
        f.stream.push(c::Op::bytes,tail_address,5,tail);f.draw(0,&words);
        auto image=fixture_readback(*f.device,false);const auto at=(size_t(2)*image.width+4)*4;CHECK(!image.bgra[at] && !image.bgra[at+1] && !image.bgra[at+2]);
        auto t=f.finish();CHECK(t.textures.uploads==1 && t.textures.invalidations==(core::live::texture_revalidate_enabled()?1u:levels->size())); // The other views overlapping the tail compare on their own bind.
        f.stream.push(c::Op::lock,c::payload::Lock{{},0x7000,tail_address,1});f.draw(0,&words);
        t=f.finish();CHECK(t.textures.locked_reads==1 && t.textures.white_substitutions==1 && !t.textures.read_bytes);
        f.stream.push(c::Op::unlock,c::payload::Lock{{},0x7000,0,0});f.unavailable_address=tail_address;f.draw(0,&words);
        t=f.finish();CHECK(t.textures.read_failures==1 && t.textures.white_substitutions==1 && !t.textures.uploads);
        f.unavailable_address=0;f.draw(0,&words);t=f.finish();CHECK(t.textures.uploads==1 && !t.textures.white_substitutions);
    }
    const std::array<FetchWords,4> hud_fetches{{
        {0x04004800,0x11A67054,0x003FE1FF,0x00280D10,3,0x200},
        {0x01000000,0x11155054,0x000FE07F,0x00280D10,3,0x200},
        fetch(20,8,8,false,1),fetch(15,8,8,false,1)}};
    for(size_t fixture=0;fixture<hud_fetches.size();++fixture) {
        Fixture f;auto words=hud_fetches[fixture];words[0]&=~3u;
        if(fixture>=2){words[5]|=0x20000|2048;words[4]=(1u<<2)|(3u<<6);}
        if(fixture==3)words[3]|=63u<<13;
        const auto decoded=texture_fetch(words);const auto levels=texture_mips(decoded);CHECK(levels);
        for(const auto& mip:*levels) {
            const auto& layout=mip.layout;auto& raw=f.memory[mip.range.address];raw.resize(std::max(raw.size(),size_t(mip.range.length)));
            for(uint32_t y=0;y<layout.rows;++y)for(uint32_t x=0;x<(layout.width+layout.block_edge-1)/layout.block_edge;++x) {
                auto* block=raw.data()+((y+layout.origin_y)*layout.pitch_blocks+x+layout.origin_x)*layout.block_bytes;
                if(decoded.format==20){block[0]=std::byte{255};block[8]=std::byte{0xE0};block[9]=std::byte{7};}
                else {block[0]=block[1]=std::byte{0xF0};}
            }
        }
        for(auto& [address,raw]:f.memory)texture_endian(raw,decoded.endian);
        put(f.shadow,12616,0x71700000);f.draw(0,&words);f.draw(0,&words);
        const auto image=fixture_readback(*f.device,false);const auto at=(size_t(2)*image.width+4)*4;
        CHECK(image.bgra[at]==0 && image.bgra[at+2]==0 && std::abs(int(image.bgra[at+1])-(fixture==3?128:255))<=1);
        const auto t=f.finish();CHECK(t.textures.uploads==1 && t.targets.guest_texture_binds==2 && t.targets.binding_hits==1 && !t.textures.white_substitutions);
        CHECK(!t.textures.base_mip_binds && !t.textures.mip_fallbacks);
    }
    {
        Fixture f;f.bind(0x9000,surface(7));f.clear(1,0xFF0000FF);auto words=f.resolve(6);
        words[4]=1u<<6;words[5]|=0x30000;put(f.shadow,12616,0x71700000);f.draw(0,&words);f.draw(0,&words);
        const auto t=f.finish();CHECK(t.targets.resolve_texture_binds==2 && t.textures.base_mip_binds==2 && t.textures.mip_fallbacks==1 && !t.textures.white_substitutions && !t.textures.uploads);
    }
    {
        Fixture f;auto words=fetch();put(f.shadow,12616,0x71700000);f.read_unavailable=true;
        f.draw(0,&words);f.draw(0,&words);auto t=f.finish();CHECK(t.textures.white_substitutions==2 && t.textures.read_failures==1);
        f.read_unavailable=false;const auto layout=texture_layout(texture_fetch(words));CHECK(layout);auto& raw=f.memory[0x20000];raw.resize(layout->guest_bytes);
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x){raw[(y*layout->pitch_blocks+x)*4+1]=std::byte{255};raw[(y*layout->pitch_blocks+x)*4+3]=std::byte{255};}
        f.draw(0,&words);const auto image=fixture_readback(*f.device,false);const auto at=(size_t(2)*image.width+4)*4;
        CHECK(image.bgra[at]==0 && image.bgra[at+1]==255 && image.bgra[at+2]==0);
        t=f.finish();CHECK(t.textures.uploads==1 && !t.textures.white_substitutions && !t.textures.read_failures);
    }
    {
        Fixture f;f.bind(0x9000,surface(7));f.clear(1,0xFFFF0000);auto words=f.resolve(6);
        // The watchdog must remember a resolve even if an intervening memory upload erased its GPU version.
        std::vector<std::byte> overwrite(texture_layout(texture_fetch(words))->guest_bytes);
        f.stream.push(c::Op::bytes,0x20000,5,overwrite);put(f.shadow,12616,0x71700000);f.draw(0,&words);
        const auto t=f.finish();CHECK(t.targets.guest_texture_binds==1 && t.targets.resolve_guest_binds==1);
    }
    for(uint32_t code=27;code<=32;++code)for(float color:{-0.25f,1.25f}) {
        Fixture f;f.bind(0x9000,surface(7));f.draw(color);auto words=f.resolve(code);
        words[0]|=0x55u<<2;words[3]|=1u|(63u<<13); // Undo the PS's doubling with fetch exponent -1.
        f.bind(0x9100,surface(7,4,4,64));f.draw(0,&words);auto pixels=f.pixels(f.resolve(32));
        uint16_t half;std::memcpy(&half,pixels.data()+(2*4+2)*8,2);CHECK(half==(color<0?0xB400:0x3D00));
        const auto t=f.finish();CHECK(t.targets.resolve_texture_binds==1 && !t.targets.guest_texture_binds && !t.unknown_state_words);
    }
    for(uint32_t swizzle:{0x688u,0xA0Au})for(uint32_t color:{0xFFFF0000u,0xFF0000FFu}) {
        Fixture f;f.bind(0x9000,surface(7));f.clear(1,color);
        auto words=f.resolve(4,0,4,4,nullptr,0,0,swizzle);
        put(f.shadow,12616,0x71700000);f.draw(0,&words);const auto image=fixture_readback(*f.device,false);
        const auto at=(size_t(2)*image.width+4)*4;
        CHECK(image.bgra[at]==(color==0xFF0000FFu?255:0) && image.bgra[at+2]==(color==0xFFFF0000u?255:0));
        const auto pixels=f.pixels(words);const bool high_red=(color==0xFFFF0000u)==(swizzle==0xA0A);
        CHECK(value(pixels)==float(high_red) && value(pixels,8)==float(!high_red));
        auto raw=f.memory[0x20000];texture_endian(raw,1);uint16_t packed;std::memcpy(&packed,raw.data(),2);
        CHECK(packed==(high_red?0xF800:0x001F));
        const auto t=f.finish();CHECK(t.targets.resolve_texture_binds==1 && !t.targets.guest_texture_binds && !t.unknown_state_words);
        f.stream.push(c::Op::bytes,0x20000,5,f.memory[0x20000]);f.draw(0,&words);
        const auto uploaded=fixture_readback(*f.device,false);
        CHECK(uploaded.bgra[at]==image.bgra[at] && uploaded.bgra[at+2]==image.bgra[at+2]);
        const auto guest=f.finish();CHECK(guest.textures.uploads==1 && guest.targets.guest_texture_binds==1 && !guest.targets.resolve_texture_binds);
    }
    {   // B10: a mapping change that only added pages (address 1) keeps a texture whose bytes are unchanged.
        Fixture f;f.generation=7;auto words=fetch(6,4,4,true,2);const auto layout=texture_layout(texture_fetch(words));CHECK(layout);
        f.memory[0x20000].assign(layout->guest_bytes,std::byte{0x40});put(f.shadow,12616,0x71700000);
        f.draw(0,&words);auto t=f.finish();CHECK(t.textures.uploads==1 && t.textures.read_bytes==layout->guest_bytes);
        const auto added=[&](uint64_t generation){f.stream.push(c::Op::mapping,1,generation,{});f.snapshot();f.stream.send(*f.device);f.draw(0,&words);return f.finish();};
        t=added(2);CHECK(!t.textures.uploads && !t.textures.invalidations && t.textures.cache_hits && t.textures.read_bytes==layout->guest_bytes);
        f.draw(0,&words);t=f.finish();CHECK(!t.textures.uploads && !t.textures.read_bytes); // Checked once per change.
        // Changed bytes upload again, so the kept entry can never show stale content.
        f.memory[0x20000][0]=std::byte{0x41};t=added(3);CHECK(t.textures.uploads==1 && t.textures.invalidations==1);
        f.memory[0x20000][0]=std::byte{0x40};t=added(4);CHECK(t.textures.uploads==1);
        // A read that fails after the change behaves like the full invalidation: white now, a fresh read later.
        f.read_unavailable=true;t=added(5);CHECK(!t.textures.uploads && t.textures.read_failures==1 && t.textures.white_substitutions==1);
        f.read_unavailable=false;f.draw(0,&words);t=f.finish();CHECK(t.textures.uploads==1);
        // Address 0 (pages may have left): every texture goes, as before.
        f.stream.push(c::Op::mapping,0,6,{});f.snapshot();f.stream.send(*f.device);f.draw(0,&words);t=f.finish();
        CHECK(t.textures.uploads==1 && t.textures.invalidations==1);
    }
    {
        Fixture f;f.generation=7;auto words=fetch(6,4,4,true,2);const auto layout=texture_layout(texture_fetch(words));CHECK(layout);
        f.memory[0x20000].resize(layout->guest_bytes);put(f.shadow,12616,0x71700000);f.draw(0,&words); // Warm the guest upload and slot cache.
        f.bind(0x9000,surface(7));f.clear(1,0xFF0000FF);words=f.resolve(6);
        put(f.shadow,12616,0x71700000);f.draw(0,&words);f.draw(0,&words);
        auto image=fixture_readback(*f.device,false);const auto at=(size_t(2)*image.width+4)*4;
        CHECK(image.bgra[at]==255 && image.bgra[at+2]==0);
        f.bind(0x9000,surface(7));f.clear(1,0xFFFF0000);f.resolve(6); // Same address, words, owner and frame.
        put(f.shadow,12616,0x71700000);f.draw(0,&words);image=fixture_readback(*f.device,false);
        CHECK(image.bgra[at]==0 && image.bgra[at+2]==255);
        f.stream.push(c::Op::mapping,0,1,{});f.snapshot();f.stream.send(*f.device);f.draw(0,&words);
        auto t=f.finish();CHECK(t.targets.guest_texture_binds==1 && t.targets.resolve_texture_binds==4 && !t.targets.resolve_guest_binds);
        CHECK(t.textures.uploads==1 && t.textures.read_bytes==layout->guest_bytes && t.targets.binding_hits && !t.targets.resolve_never_bound && !t.targets.resolve_pending);
        f.bind(0x9000,surface(7));f.clear(1,0xFFFFFFFF);f.resolve(6);words=f.resolve(6);
        t=f.finish();CHECK(t.targets.resolve_never_bound==1 && t.targets.resolve_pending==1);
        words[0]&=~3u;put(f.shadow,12616,0x71700000);f.draw(0,&words);
        t=f.finish();CHECK(t.targets.resolve_texture_binds==1 && !t.targets.resolve_pending && !t.targets.resolve_guest_binds && !t.textures.read_bytes);
        // A freed allocation's reader is unavailable even when the stale fetch has SFR's valid type 0.
        f.generation=0;f.read_unavailable=true;f.stream.push(c::Op::mapping,0,2,{});f.snapshot();f.stream.send(*f.device);f.draw(0,&words);
        t=f.finish();CHECK(!t.targets.resolve_texture_binds && !t.targets.guest_texture_binds && !t.textures.read_bytes && t.textures.read_failures==1 && t.textures.white_substitutions==1);
    }
    for(uint32_t scale:{2u,4u})for(uint32_t mode:{1u,2u})for(uint32_t format:{0u,7u}) {
        Fixture f({},scale);f.bind(0x9000,surface(format,80,32,0,mode));
        put(f.shadow,12832,std::bit_cast<uint32_t>(80.0f));put(f.shadow,12836,std::bit_cast<uint32_t>(32.0f));
        f.clear(1,0xFF0000FF);const Rect bottom{20,16,80,32};f.clear(1,0xFFFF0000,0.25f,0,&bottom);
        const auto code=format==7?32u:6u,bytes=format==7?8u:4u;
        auto words=f.resolve(code,0,80,32);auto p=f.pixels(words);
        const auto red=[&](const auto& pixels,uint32_t x,uint32_t y){const auto at=(size_t(y)*80+x)*bytes;
            if(format==7){uint16_t half;std::memcpy(&half,pixels.data()+at,2);return half==0x3C00;}return pixels[at]==std::byte{255};};
        CHECK(!red(p,0,0) && red(p,79,31) && red(p,20,16) && !red(p,19,16));
        f.clear(1,0xFF00FF00);words=f.resolve(code,0x100,80,32,&bottom);p=f.pixels(words);
        CHECK(!red(p,0,0) && red(p,79,31)); // A 60x16 pixel update preserves the previous destination exterior.
        words=f.resolve(code,0,80,32);p=f.pixels(words);
        const auto green=[&](uint32_t x,uint32_t y){const auto at=(size_t(y)*80+x)*bytes+(format==7?2:1);
            if(format==7){uint16_t half;std::memcpy(&half,p.data()+at,2);return half==0x3C00;}return p[at]==std::byte{255};};
        CHECK(green(19,31) && !green(20,16) && !green(79,31) && green(79,15));
        const auto t=f.finish();CHECK(!t.targets.unknown_resolve_recipes && (mode==1?t.targets.requested_samples_2:t.targets.requested_samples_4));
        CHECK(format==7?t.targets.resolve_copies==3:t.targets.resolve_blits==3);
    }
    {
        const auto directory=files.root/"resolves";_putenv_s("CORE_FRAME_DUMP",(directory.string()+",1").c_str());_putenv_s("CORE_LIVE_DUMP_RESOLVES","1");
        Fixture f;f.bind(0x9000,surface(7));f.clear(1,0xFFFFFFFF);f.resolve(6,0x100);
        fixture_readback(*f.device,false);f.resolve(6);f.finish(); // A diagnostic readback may submit a prefix without ending the frame.
        CHECK(SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED)));struct ComScope{~ComScope(){CoUninitialize();}} com;
        Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
        CHECK(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))));
        size_t count=0;for(const auto& entry:std::filesystem::directory_iterator(directory)) {
            CHECK(entry.path().extension()==".png");const auto name=entry.path().filename().string();
            CHECK(name.find("4x4-host-8x4")!=std::string::npos);
            std::ifstream file(entry.path(),std::ios::binary);std::array<uint8_t,24> png{};file.read(reinterpret_cast<char*>(png.data()),png.size());
            CHECK(file && png[0]==137 && png[1]=='P' && png[19]==8 && png[23]==4);++count;
            Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
            CHECK(SUCCEEDED(factory->CreateDecoderFromFilename(entry.path().c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnLoad,&decoder)));
            CHECK(SUCCEEDED(decoder->GetFrame(0,&frame)));Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
            CHECK(SUCCEEDED(factory->CreateFormatConverter(&converter)));
            CHECK(SUCCEEDED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)));
            std::array<BYTE,128> pixels{};CHECK(SUCCEEDED(converter->CopyPixels(nullptr,32,UINT(pixels.size()),pixels.data())));
            const auto expected=name.find("-000001-")!=std::string::npos?255:0;
            CHECK(pixels[0]==expected && pixels[1]==expected && pixels[2]==expected);
        }
        CHECK(count==4);FixtureCapture::directory(directory);_putenv_s("CORE_LIVE_DUMP_RESOLVES","");_putenv_s("CORE_FRAME_DUMP","");
        _putenv_s("CORE_LIVE_DUMP_RESOLVES","0");rejects([]{Fixture invalid;invalid.bind(0x9000,surface());invalid.stream.send(*invalid.device);});
        _putenv_s("CORE_LIVE_DUMP_RESOLVES","");
    }
    {
        Fixture f;f.bind(0x9000,surface(7));f.bind(0x9200,surface(1,4,4,0,0,true),true);f.draw(0.5f); // PS adds c0 to itself.
        auto p=f.pixels(f.resolve(32));uint16_t half;std::memcpy(&half,p.data()+(2*4+2)*8,2);CHECK(half==0x3C00);
        auto t=f.finish();CHECK(t.targets.created==1 && !t.targets.reinterpret_copies); // Disabled depth does not take the color's tiles.
    }
    {
        Fixture f;f.bind(0x9200,surface(1,4,4,0,0,true),true);f.clear(0x10,0,0.25f);
        f.bind(0x9000,surface(14));f.clear(0x10,0,0.75f);CHECK(value(f.pixels(f.resolve(23,0x14)))==0.75f);
        auto t=f.finish();CHECK(t.targets.created==1 && !t.targets.reinterpret_copies); // Extent lookup alone does not bind RT0.
    }
    {
        Fixture f;f.bind(0x9000,surface());f.clear(1,0xFFFF0000);auto words=f.resolve(6);
        f.bind(0x9100,surface(14));f.clear(1,0xFFFF0000);
        CHECK(f.pixels(words)[0]==std::byte{255}); // Resolve owns its pixels after EDRAM is reused.
        f.bind(0x9000,surface());auto p=f.pixels(f.resolve(6));
        CHECK(p[0]==std::byte{} && p[1]==std::byte{} && p[2]==std::byte{128} && p[3]==std::byte{63}); // Float 1.0 bits, not the old red RT.
        for(unsigned i=0;i<6;++i){f.bind(0x9000,surface());f.clear(1,0xFF0000FF);f.bind(0x9100,surface(14));f.clear(1,0xFFFF0000);}
        auto t=f.finish();CHECK(t.targets.created==2 && t.targets.cache_hits>=12 && t.targets.reinterpret_copies==1 && !t.targets.unknown_resolve_recipes);
    }
    {
        Fixture f;f.bind(0x9000,surface(0,80,32));put(f.shadow,12832,std::bit_cast<uint32_t>(160.0f));put(f.shadow,12836,std::bit_cast<uint32_t>(32.0f));
        f.clear(1,0xFFFF0000);const Rect bottom{0,16,80,32};f.clear(1,0xFF0000FF,0.25f,0,&bottom);
        f.bind(0x9100,surface(0,160,16));auto p=f.pixels(f.resolve(6,0,160,16));
        CHECK(p[0]==std::byte{255} && p[80*4+2]==std::byte{255});
        auto t=f.finish();CHECK(t.targets.created==1 && t.targets.reinterpret_copies==1 && !t.targets.unknown_resolve_recipes);
    }
    {
        Fixture f;f.bind(0x9000,surface(0,160,16));put(f.shadow,12832,std::bit_cast<uint32_t>(160.0f));put(f.shadow,12836,std::bit_cast<uint32_t>(16.0f));f.clear(1,0xFFFF0000);
        f.bind(0x9100,surface(0,80,16,1));f.clear(1,0xFF0000FF); // Only the second EDRAM tile changes owners.
        f.bind(0x9000,surface(0,160,16));auto p=f.pixels(f.resolve(6,0,160,16));
        CHECK(p[0]==std::byte{255} && p[80*4+2]==std::byte{255});
        auto t=f.finish();CHECK(t.targets.created==2 && t.targets.reinterpret_copies==2 && !t.targets.unknown_resolve_recipes);
    }
    {
        Fixture f;f.bind(0x9000,surface(7,80,16));put(f.shadow,12832,std::bit_cast<uint32_t>(160.0f));put(f.shadow,12836,std::bit_cast<uint32_t>(16.0f));f.clear(1,0xFF0000FF);
        f.bind(0x9100,surface(0,160,16));auto p=f.pixels(f.resolve(6,0,160,16));
        CHECK(p[0]==std::byte{} && p[3]==std::byte{} && p[5]==std::byte{60} && p[7]==std::byte{60});
        CHECK(f.finish().targets.reinterpret_copies==1);
    }
    {
        Fixture f;f.bind(0x9000,surface(1,80,16,0,0,true),true);put(f.shadow,12832,std::bit_cast<uint32_t>(80.0f));put(f.shadow,12836,std::bit_cast<uint32_t>(16.0f));f.clear(0x30,0,0.25f,0xA7);
        const Rect right{40,0,80,16};f.clear(0x30,0,0.75f,0x5B,&right);
        f.bind(0x9100,surface(0,80,16));auto p=f.pixels(f.resolve(6,0,80,16));
        CHECK(p[0]==std::byte{0x5B} && p[3]==std::byte{0xE8} && p[40*4]==std::byte{0xA7} && p[40*4+3]==std::byte{0xD0});
        CHECK(f.finish().targets.reinterpret_copies==1);
    }
    {
        Fixture f;f.bind(0x9000,surface(0,80,16));put(f.shadow,12832,std::bit_cast<uint32_t>(80.0f));put(f.shadow,12836,std::bit_cast<uint32_t>(16.0f));f.clear(1,0xD0A70000);
        // RGBA bytes encode stencil 0xA7 and depth 0xD00000; both aspects are copied through the read view.
        f.bind(0x9200,surface(1,80,16,0,0,true),true);auto words=f.resolve(23,0x14,80,16);auto p=f.pixels(words);
        CHECK(value(p)==0.25f);auto raw=f.memory[0x20000];texture_endian(raw,2);CHECK(raw[0]==std::byte{0xA7});
        CHECK(f.finish().targets.reinterpret_copies==1);
    }
    {
        Fixture f;f.bind(0x9000,surface(7));f.draw(0);
        const uint32_t size=3*(32u<<20),tail=0x10000+size-48;std::vector<std::byte> burst(size);
        const std::array<float,12> quad{-1,-1,.25f,1,-1,.25f,-1,1,.25f,1,1,.25f};
        for(unsigned i=0;i<quad.size();++i)put(burst,size-48+i*4,std::bit_cast<uint32_t>(quad[i]));
        f.stream.push(c::Op::bytes,0x10000,5,burst);put(f.shadow,1152+95*8,tail|3);
        for(unsigned i=0;i<4;++i)put(f.shadow,6016+i*4,std::bit_cast<uint32_t>(0.25f));
        f.snapshot();f.stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,6,0,4,0,0,0,0,0});f.stream.send(*f.device);
        auto p=f.pixels(f.resolve(32));uint16_t half;std::memcpy(&half,p.data()+(2*4+2)*8,2);CHECK(half==0x3800);
        CHECK(f.finish().draws_submitted==2); // The final upload chunk supplies the vertices.
    }
    {
        Fixture f;auto h=surface();put(h,0,0x00100004);f.bind(0x9000,h);f.clear(1,0xFFFF0000);
        put(h,0,0x80100004);f.bind(0x9100,h);auto p=f.pixels(f.resolve(6));CHECK(p[0]==std::byte{255});
        auto t=f.finish();CHECK(t.targets.created==1 && t.targets.alias_binds==1 && !t.targets.unsupported_surfaces);
    }
    {
        Fixture f;f.bind(0x9200,surface(1,4,4,0,0,true),true);f.clear(0x10,0,0.25f);
        auto bad=surface();put(bad,44,7);f.bind(0x9000,bad);f.clear(0x11,0,0.75f);
        f.draw(1);f.resolve(6); // An unknown color is skipped in Clear, Draw and Resolve.
        auto p=f.pixels(f.resolve(23,0x14));CHECK(value(p)==0.25f); // No depth fallback for selected missing colors.
        auto t=f.finish();CHECK(t.targets.unsupported_surfaces>=3 && t.targets.unknown_resolve_recipes==1);
        f.bind(0x9000,surface());f.clear(1,0xFFFF0000);p=f.pixels(f.resolve(6));CHECK(p[0]==std::byte{255});f.finish();
    }
    {
        Fixture f;auto bad=surface();put(bad,28,9u<<16);f.bind(0x9000,bad);f.clear(1,0);f.draw(1);f.resolve(6);
        auto t=f.finish();CHECK(t.targets.unsupported_surfaces==3 && !t.targets.created && !t.draws_submitted && t.targets.unknown_resolve_recipes==1);
        // Missing owned input is nonfatal; oversized surfaces lower their effective scale.
        put(f.shadow,12616,0x9300);f.snapshot();f.stream.send(*f.device);f.resolve(6);t=f.finish();CHECK(t.targets.unsupported_surfaces==1);
        bad=surface(0,8193,1);f.bind(0x9000,bad);f.clear(1,0);t=f.finish();CHECK(!t.targets.unsupported_surfaces && t.targets.created==1);
    }
    {
        Fixture f;f.generation=7;auto h=surface();f.bind(0x9000,h);f.clear(1,0xFF804020);
        put(h,4,2);f.bind(0x9100,h);auto words=f.resolve(6,0x100);auto p=f.pixels(words);
        CHECK(p[0]==std::byte{128} && p[1]==std::byte{64} && p[2]==std::byte{32});
        c::payload::Event release{};release.site.pc=0x824F1F50;release.args[0]=0xB000;f.stream.push(c::Op::observer,release);f.stream.send(*f.device);
        p=f.pixels(words);CHECK(p[0]==std::byte{128}); // The physical version survives a header alias's Release.
        f.stream.push(c::Op::mapping,0,1,{});f.snapshot();f.stream.send(*f.device);p=f.pixels(words);CHECK(p[0]==std::byte{128});
        words=f.resolve(6);p=f.pixels(words);CHECK(p[0]==std::byte{} && p[1]==std::byte{});
        auto t=f.finish();CHECK(t.targets.created==1 && t.targets.alias_binds==1 && t.targets.readback_locks==4 && !t.targets.unknown_resolve_recipes && !t.foreign_targets);
        // Clipped clear, explicit source rectangle and destination offset preserve the exterior.
        f.clear(1,0xFF0000FF);const Rect rect{1,1,3,3};f.clear(1,0xFFFF0000,0.25f,0,&rect);
        words=f.resolve(6);p=f.pixels(words);CHECK(p[0]==std::byte{} && p[2]==std::byte{255});CHECK(p[(1*4+1)*4]==std::byte{255});
        f.clear(1,0xFF00FF00);words=f.resolve(6,0,4,4,&rect,1,1);p=f.pixels(words);
        CHECK(p[2]==std::byte{255} && p[(1*4+1)*4+1]==std::byte{255});
        f.clear(1,0xFF0000FF);put(f.shadow,12824,std::bit_cast<uint32_t>(1.9f));put(f.shadow,12828,std::bit_cast<uint32_t>(1.9f));
        put(f.shadow,12832,std::bit_cast<uint32_t>(2.9f));put(f.shadow,12836,std::bit_cast<uint32_t>(2.9f));
        put(f.shadow,0x2F00,1);put(f.shadow,12852,2);put(f.shadow,12860,4);put(f.shadow,12864,4);f.clear(1,0xFF00FF00);
        words=f.resolve(6);p=f.pixels(words);CHECK(p[(1*4+1)*4+2]==std::byte{255} && p[(1*4+2)*4+1]==std::byte{255});
        f.finish();
    }
    for(auto code:{27u,32u}) {
        Fixture f;auto h=surface(7);put(h,28,be_word(h,28)|(3u<<20));f.bind(0x9000,h);f.draw(1.25f);
        auto words=f.resolve(code,61u<<26);auto p=f.pixels(words);uint16_t half;std::memcpy(&half,p.data()+(2*4+2)*(code==27?2:8),2);
        CHECK(half==0x4100);auto t=f.finish();CHECK(t.draws_submitted==1 && !t.draws_skipped_not_ready && !t.targets.unknown_resolve_recipes);
        words=f.resolve(code);p=f.pixels(words);std::memcpy(&half,p.data()+(2*4+2)*(code==27?2:8),2);CHECK(half==0x4D00);f.finish();
    }
    for(auto size:{std::pair{55u,45u},std::pair{110u,90u},std::pair{112u,92u},std::pair{64u,64u},std::pair{16u,16u},std::pair{1u,1u},std::pair{880u,720u}}) {
        Fixture f;f.bind(0x9000,surface(7,size.first,size.second));put(f.shadow,12832,std::bit_cast<uint32_t>(float(size.first)));put(f.shadow,12836,std::bit_cast<uint32_t>(float(size.second)));
        f.clear(1,0xFFFFFFFF);auto words=f.resolve(32,0x100,size.first,size.second);auto p=f.pixels(words);uint16_t half;std::memcpy(&half,p.data()+p.size()-2,2);CHECK(half==0x3C00);
        auto t=f.finish();CHECK(t.targets.created==1 && t.targets.resolve_copies==1 && !t.targets.unknown_resolve_recipes);
    }
    for(auto code:{4u,27u,32u}) {
        Fixture f;f.bind(0x9000,surface(7));f.clear(1,0xFF804020);auto words=f.resolve(code,0x100);auto p=f.pixels(words);auto t=f.finish();
        CHECK(!t.targets.unknown_resolve_recipes && t.targets.readback_locks==1);
        if(code==4){CHECK(value(p)==4.0f/31 && value(p,4)==16.0f/63 && value(p,8)==16.0f/31);CHECK(t.targets.resolve_blits==1);}
        else {uint16_t half;std::memcpy(&half,p.data(),2);CHECK(half>0x3800 && half<0x3900);if(code==32)CHECK(t.targets.resolve_copies==1);else CHECK(t.targets.resolve_blits==1);}
    }
    {
        Fixture f;f.bind(0x9000,surface(1,4,4,0,1,true),true);f.clear(0x30,0,0.25f,0xA7);
        const Rect rect{1,1,3,3};f.clear(0x30,0,0.75f,0x5B,&rect);
        // Requested null color attachments suppress the depth-only fallback.
        f.clear(0x11,0,1);auto words=f.resolve(23,0x14);auto p=f.pixels(words);CHECK(value(p)==0.25f && value(p,(1*4+1)*4)==0.75f);
        auto raw=f.memory[0x20000];texture_endian(raw,2);auto l=texture_layout(texture_fetch(words));CHECK(l);
        CHECK(raw[tiled_offset(0,0,l->pitch_blocks,4)]==std::byte{0xA7});CHECK(raw[tiled_offset(1,1,l->pitch_blocks,4)]==std::byte{0x5B});
        auto t=f.finish();CHECK(t.targets.requested_samples_2 && !t.targets.unknown_sample_words && !t.targets.unknown_resolve_recipes);
    }
    {
        Fixture f;f.bind(0x9000,surface(7));f.clear(1,0xFFFFFFFF);const Rect rect{0,0,2,2};
        // The first partial resolve must inherit bytes that have never been on the GPU.
        auto words=fetch(6,4,4,true,2);auto l=texture_layout(texture_fetch(words));CHECK(l);auto& raw=f.memory[0x20000];raw.resize(l->guest_bytes);
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x)raw[tiled_offset(x,y,l->pitch_blocks,4)+2]=std::byte{255};texture_endian(raw,2);
        words=f.resolve(6,0,4,4,&rect,1,1);auto p=f.pixels(words);CHECK(p[0]==std::byte{} && p[2]==std::byte{255});CHECK(p[(1*4+1)*4]==std::byte{255});
        auto t=f.finish();CHECK(!t.targets.unknown_resolve_recipes);
    }
    {
        Fixture f;f.bind(0x9000,surface());f.clear(1,0xFFFF0000);
        auto words=f.resolve(6,0,4,4,nullptr,0,0,0x60A);auto p=f.pixels(words);CHECK(p[0]==std::byte{} && p[2]==std::byte{255});
        auto t=f.finish();CHECK(t.targets.resolve_blits==1 && !t.targets.unknown_resolve_recipes);
    }
    {
        Fixture f;f.bind(0x9000,surface(7));f.clear(1,0xFFFFFFFF);f.snapshot();
        c::payload::Resolve present{};present.args[3]=0x71702000;f.stream.push(c::Op::resolve,present);f.stream.send(*f.device);
        auto t=f.finish();CHECK(t.targets.resolve_blits==1 && !t.targets.unknown_resolve_recipes);
        auto image=fixture_readback(*f.device,false);CHECK(image.bgra[(2*image.width+4)*4]==255 && image.bgra[(10*image.width+20)*4]==0);
    }
    {
        Fixture f((files.root/"tap").string()+",1");f.bind(0x9000,surface(1,4,4,0,0,true),true);f.clear(0x30,0,0.75f,0x5B);
        auto words=f.resolve(23,0x14);CHECK(value(f.pixels(words))==0.75f);f.finish();
    }
    {
        // The switch travels in the tap: a replay rebuilds the same descriptors, so it reads and writes the same guest bytes.
        Fixture f((files.root/"tap-aniso").string()+",1",Scale(2),Scale(1),8);put(f.shadow,12616,0x71700000);
        auto words=fetch();words[3]|=(1u<<19)|(1u<<21);f.draw(0,&words);const auto t=f.finish();CHECK(t.targets.sampler_writes==1);
    }
    CHECK(replay_live(files.root/"tap-aniso/stream.livetap",files.root/"replay-aniso")==1);
    {
        std::ifstream tap(files.root/"tap-aniso/stream.livetap",std::ios::binary);std::array<uint32_t,14> header{};tap.read(reinterpret_cast<char*>(header.data()),sizeof(header));
        CHECK(tap && header[2+8]==(8u<<8));
    }
    CHECK(replay_live(files.root/"tap/stream.livetap",files.root/"replay-a")==1);
    CHECK(replay_live(files.root/"tap/stream.livetap",files.root/"replay-b")==1);
    for(const auto& file:std::filesystem::directory_iterator(files.root/"replay-a")) {
        const auto read=[](const auto& path){std::ifstream f(path,std::ios::binary);CHECK(f.is_open());return std::vector<char>{std::istreambuf_iterator<char>(f),{}};};
        CHECK(read(file.path())==read(files.root/"replay-b"/file.path().filename()));
    }
    FixtureCapture::directory(files.root/"replay-a");
}
int main(int argc,char** argv) try {
    if(argc==2 && std::string_view(argv[1])=="--render-sizes"){warp(true);return 0;}
    CHECK(argc==1 || ((argc==2 || argc==3) && std::string_view(argv[1])=="--warp"));FixtureCapture capture(argc==3?argv[2]:nullptr);helpers();if(argc>=2)warp();return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
