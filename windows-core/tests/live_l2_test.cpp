// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/tap.h"
#include "live/state.h"
#include "live_l4_fixture.h"
#include "shaders/container.h"
#include "shaders/dxc.h"
#include <fstream>
#include <iostream>
#include <iterator>

using namespace core::live;
using namespace sfr::shaders;
namespace c=core::capture;
#define CHECK(x) require(bool(x),#x)
template<class F> void rejects(F f) {bool failed=false;try{f();}catch(const std::exception&){failed=true;}CHECK(failed);}
FetchWords fetch(uint32_t format=6,bool tiled=false,uint32_t width=4,uint32_t height=4) {
    return {2u|(1u<<22)|(tiled?0x80000000u:0),0x20000u|format,(width-1)|((height-1)<<13),0x688u<<1,0,1u<<9};
}
void formats() {
    auto w=fetch();w[0]|=5u<<10;w[1]|=3u<<6;w[3]|=63u<<13;w[4]=(3u<<2)|(9u<<6);w[5]|=0x30000|2048;
    auto f=texture_fetch(w);CHECK(f.type==2 && f.base==0x20000 && f.width==4 && f.height==4 && f.pitch==32);
    CHECK(f.format==6 && f.endian==3 && f.exponent==-1 && f.min_mip==3 && f.max_mip==9 && f.packed && f.mip==0x30000);
    CHECK(physical_offset(0xE001F000)==0x20000 && physical_offset(0xA0020000)==0x20000 && physical_offset(0xC0020000)==0x20000);
    CHECK(texture_mapping(0x688)==D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING);
    CHECK(texture_mapping(0x60A)==D3D12_ENCODE_SHADER_4_COMPONENT_MAPPING(2,1,0,3));
    auto linear=texture_layout(texture_fetch(fetch()));CHECK(linear && linear->pitch_blocks==64 && linear->guest_bytes==784);
    std::vector<std::byte> rows(linear->guest_bytes);rows[256]=std::byte{0x5A};CHECK(texture_pixels(rows,*linear,0)[16]==std::byte{0x5A});
    rejects([]{texture_mapping(6);});
    const std::array<std::array<uint32_t,4>,5> offsets{{
        {1,1,16,8},{2,2,16,32},{4,4,16,256},{8,8,16,512},{16,32,16,1024}}};
    for(auto p:offsets){CHECK(tiled_offset(1,0,32,p[0])==p[1]);CHECK(tiled_offset(0,1,32,p[0])==p[2]);CHECK(tiled_offset(0,2,32,p[0])==p[3]);}
    CHECK(tiled_offset(0,8,32,4)==1152 && tiled_offset(0,16,32,4)==2048);
    CHECK(tiled_offset(32,0,64,4)==4096 && tiled_offset(0,32,64,4)==8192);
    rejects([]{tiled_offset(0,0,32,3);});
    const std::array<uint32_t,6> codes{2,6,15,18,19,20};
    for(auto code:codes) {
        auto decoded=texture_fetch(fetch(code,true,code>=18?128:32,code>=18?128:32));
        decoded.pitch=decoded.width;auto layout=texture_layout(decoded);CHECK(layout && layout->tiled);
        std::vector<std::byte> tile(layout->guest_bytes);
        // Independent hand-built tile: (0,0), (1,0), (0,1), (0,2), with distinct blocks.
        const auto bytes=layout->block_bytes;const auto p=offsets[std::countr_zero(bytes)];
        for(auto [at,value]:{std::pair{0u,1u},{p[1],2u},{p[2],3u},{p[3],4u}})
            std::fill_n(tile.begin()+at,bytes,std::byte(value));
        auto pixels=texture_pixels(tile,*layout,0);
        if(code==15){CHECK(pixels[0]==std::byte{17} && pixels[1]==std::byte{0});CHECK(pixels[4]==std::byte{34});CHECK(pixels[32*4]==std::byte{51});CHECK(pixels[64*4]==std::byte{68});}
        else {const auto row=size_t(32)*bytes;CHECK(pixels[0]==std::byte{1} && pixels[bytes]==std::byte{2} && pixels[row]==std::byte{3} && pixels[row*2]==std::byte{4});}
    }
    const std::array<std::byte,4> original{std::byte{0x12},std::byte{0x34},std::byte{0x56},std::byte{0x78}};
    for(unsigned mode=0;mode<4;++mode){auto b=original;texture_endian(b,mode);
        CHECK(b[0]==original[mode==0?0:mode==1?1:mode==2?3:2]);texture_endian(b,mode);CHECK(b==original);}
    rejects([&]{auto b=original;texture_endian(std::span(b).first(3),2);});
    for(auto code:codes)for(unsigned mode=0;mode<4;++mode) {
        auto l=texture_layout(texture_fetch(fetch(code)));CHECK(l);
        std::vector<std::byte> raw(l->guest_bytes);for(size_t i=0;i<raw.size();++i)raw[i]=std::byte(i&255);
        const auto reference=texture_pixels(raw,*l,0);texture_endian(raw,mode);CHECK(texture_pixels(raw,*l,mode)==reference);
    }
    for(auto [width,height,ox,oy]:{std::array{8u,8u,16u,0u},std::array{64u,8u,0u,16u},std::array{32u,32u,0u,0u}}) {
        auto f=texture_fetch(fetch(6,false,width,height));f.packed=true;auto l=texture_layout(f);CHECK(l && l->origin_x==ox && l->origin_y==oy);
        std::vector<std::byte> raw(l->guest_bytes);std::fill_n(raw.begin()+(size_t(oy)*l->pitch_blocks+ox)*4,4,std::byte{0x77});CHECK(texture_pixels(raw,*l,0)[0]==std::byte{0x77});
    }
    for(auto code:{18u,19u,20u})for(bool tiled:{false,true}) {
        auto f=texture_fetch(fetch(code,tiled,8,8));f.packed=true;auto l=texture_layout(f);CHECK(l && l->origin_x==4 && !l->origin_y);
        const auto offset=tiled?(code==18?256u:512u):4*l->block_bytes;
        std::vector<std::byte> raw(l->guest_bytes);std::fill_n(raw.begin()+offset,l->block_bytes,std::byte{0x6A});
        auto p=texture_pixels(raw,*l,0);CHECK(p[0]==std::byte{0x6A} && p[l->block_bytes-1]==std::byte{0x6A});
    }
    auto rgba=texture_layout(texture_fetch(fetch(15,false,1,1)));CHECK(rgba);
    std::vector<std::byte> packed(rgba->guest_bytes);packed[0]=std::byte{0x21};packed[1]=std::byte{0xF4};
    CHECK(texture_pixels(packed,*rgba,0)==std::vector<std::byte>({std::byte{17},std::byte{34},std::byte{68},std::byte{255}}));
    // BC software fallback is needed only for non-block-aligned base extents.
    for(auto code:{18u,19u,20u}) {
        auto l=texture_layout(texture_fetch(fetch(code,false,3,2)));CHECK(l && l->decode_bc && l->format==DXGI_FORMAT_R8G8B8A8_UNORM);
        std::vector<std::byte> block(l->guest_bytes);const auto color=code==18?0:8;
        block[color+1]=std::byte{0xF8}; // RGB565 red, all color indices zero.
        if(code==19)std::fill_n(block.begin(),8,std::byte{0xFF});if(code==20)block[0]=std::byte{255};
        auto p=texture_pixels(block,*l,0);CHECK(p.size()==24);
        for(size_t i=0;i<p.size();i+=4)CHECK(p[i]==std::byte{255} && p[i+1]==std::byte{0} && p[i+2]==std::byte{0} && p[i+3]==std::byte{255});
        // Native BC layout must retain the whole block without channel conversion.
        l=texture_layout(texture_fetch(fetch(code)));CHECK(l && !l->decode_bc);CHECK(texture_pixels(block,*l,0)==block);
    }
    auto transparent=texture_layout(texture_fetch(fetch(18,false,1,1)));CHECK(transparent);
    std::vector<std::byte> bc1(transparent->guest_bytes);bc1[4]=std::byte{3};CHECK(texture_pixels(bc1,*transparent,0)[3]==std::byte{0});
    auto alpha=texture_layout(texture_fetch(fetch(20,false,1,1)));CHECK(alpha);
    std::vector<std::byte> bc3(alpha->guest_bytes);bc3[0]=std::byte{10};bc3[1]=std::byte{20};bc3[2]=std::byte{6};CHECK(texture_pixels(bc3,*alpha,0)[3]==std::byte{0});
    bc3[2]=std::byte{7};CHECK(texture_pixels(bc3,*alpha,0)[3]==std::byte{255});
    CHECK(!texture_layout(texture_fetch(fetch(63))));
    auto empty=texture_fetch(fetch());empty.width=0;CHECK(!texture_layout(empty));
    auto cube=fetch();cube[5]=3u<<9;CHECK(!texture_layout(texture_fetch(cube)));
    auto l=texture_layout(texture_fetch(fetch()));CHECK(l);rejects([&]{texture_pixels({},*l,0);});
    TextureRange r{100,20};CHECK(r.overlaps(119,1) && r.overlaps(99,2));CHECK(!r.overlaps(120,1) && !r.overlaps(0,100) && !r.overlaps(110,0));
}
void samplers() {
    const std::array<D3D12_TEXTURE_ADDRESS_MODE,8> modes{D3D12_TEXTURE_ADDRESS_MODE_WRAP,D3D12_TEXTURE_ADDRESS_MODE_MIRROR,D3D12_TEXTURE_ADDRESS_MODE_CLAMP,D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE,D3D12_TEXTURE_ADDRESS_MODE_CLAMP,D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE,D3D12_TEXTURE_ADDRESS_MODE_BORDER,D3D12_TEXTURE_ADDRESS_MODE_BORDER};
    for(unsigned i=0;i<8;++i){auto w=fetch();w[0]|=(i<<10)|(i<<13)|(i<<16);const auto d=texture_sampler(w);CHECK(d.AddressU==modes[i] && d.AddressV==modes[i] && d.AddressW==modes[i]);}
    for(unsigned bits=0;bits<8;++bits){auto w=fetch();w[3]|=((bits&1)<<23)|(((bits>>1)&1)<<19)|(((bits>>2)&1)<<21);const auto d=texture_sampler(w);CHECK(uint32_t(d.Filter)==((bits&1)|((bits&2)<<1)|((bits&4)<<2)));}
    auto w=fetch();w[3]|=5u<<25;w[4]=(3u<<2)|(9u<<6)|(976u<<12);w[5]|=1;
    auto d=texture_sampler(w);CHECK(d.Filter==D3D12_FILTER_ANISOTROPIC && d.MaxAnisotropy==16 && d.MipLODBias==-1.5f && d.MinLOD==3 && d.MaxLOD==9);
    for(auto color:d.BorderColor)CHECK(color==1);
    w[5]&=~3u;d=texture_sampler(w);for(auto color:d.BorderColor)CHECK(color==0);
    w[3]=(w[3]&~(3u<<23))|(2u<<23);d=texture_sampler(w);CHECK(d.MinLOD==0 && d.MaxLOD==0);
    // CORE_ANISOTROPY: 0 is byte-identical, and only linear min and mag outside base-map mode take the level.
    const auto same=[](const D3D12_SAMPLER_DESC& a,const D3D12_SAMPLER_DESC& b){return !std::memcmp(&a,&b,sizeof(a));};
    for(uint32_t bits=0;bits<256;++bits) {
        auto f=fetch();f[0]|=(bits&7)<<10;f[3]|=(bits&3)<<19|((bits>>2)&3)<<21|((bits>>4)&3)<<23|((bits>>6)&1?5u:0u)<<25;f[4]=(1u<<2)|(5u<<6)|(976u<<12);f[5]|=bits>>7;
        const auto base=texture_sampler(f);CHECK(same(base,texture_sampler(f,0)));
        const bool forced=(bits&3) && ((bits>>2)&3) && ((bits>>4)&3)!=2;
        for(uint32_t level:{2u,4u,8u,16u}) {
            auto a=texture_sampler(f,level);
            if(!forced){CHECK(same(a,base));continue;}
            CHECK(a.Filter==D3D12_FILTER_ANISOTROPIC && a.MaxAnisotropy==std::max(level,base.MaxAnisotropy));
            a.Filter=base.Filter;a.MaxAnisotropy=base.MaxAnisotropy;CHECK(same(a,base));
        }
    }
    // Word 3 values from the logged frames: the race's textures take the level, the shadow map's base-map point does not.
    for(auto [word3,forced]:{std::pair{0x00280D10u,true},std::pair{0x00F80D10u,true},std::pair{0x00280C14u,true},std::pair{0x01000D11u,false}}) {
        auto f=fetch();f[3]=word3;CHECK(same(texture_sampler(f),texture_sampler(f,0)));
        CHECK((texture_sampler(f,16).Filter==D3D12_FILTER_ANISOTROPIC)==forced);
    }
    CHECK(debug_flags("white_tex,no_depth,white_reasons")==uint32_t(white_tex|no_depth|white_reasons));
    for(const char* bad:{"directory","directory,0","directory,1;","directory,3-1","directory,1-10001"})rejects([&]{FrameSelection{bad,"CORE_LIVE_TAP"};});
    FrameSelection selection("directory,1;3-5");CHECK(selection.frames==std::set<uint64_t>({1,3,4,5}));
}
struct Files {
    std::filesystem::path root=std::filesystem::temp_directory_path()/("live-l2-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    Files(){CHECK(std::filesystem::create_directory(root));_putenv_s("CORE_SHADER_CACHE",(root/"shaders.cache").string().c_str());_putenv_s("CORE_PSO_MANIFEST",(root/"psos").string().c_str());_putenv_s("CORE_LIVE_DEBUG","");}
    ~Files(){_putenv_s("CORE_SHADER_CACHE","");_putenv_s("CORE_PSO_MANIFEST","");std::error_code error;std::filesystem::remove_all(root,error);}
};
std::vector<uint8_t> shader(bool vertex) {
    std::vector<uint8_t> b(548);const auto put=[&](size_t at,uint32_t value){store_be32(b,at,value);};
    put(0,0x102a1100|uint32_t(vertex));put(4,512);put(8,36);put(16,128);put(24,36);put(40,36);put(64,1);
    put(128,160);put(132,28);put(136,28);put(144,vertex?0:1);put(148,32);
    if(!vertex){put(164,80);put(168,3u<<16);put(172,1u<<16);put(176,120);b[212]='s';}
    put(512,0x12001);put(516,0x2000);
    if(vertex){put(524,(31u<<20)|(2u<<25));put(528,(57u<<16)|0xA88);put(532,3);put(536,0xF803E);put(544,0xE0000000);}
    else {put(524,0x10080001);put(528,0x0F1FF688);put(532,0x4000);put(536,0xF8000);put(544,0xE0000000);}
    return b;
}
struct Stream {
    std::vector<c::Command> commands;std::vector<std::byte> bytes;
    void push(c::Op op,uint32_t address,uint64_t value,std::span<const std::byte> data) {
        commands.push_back({op,uint32_t(bytes.size()),uint32_t(data.size()),address,value});bytes.insert(bytes.end(),data.begin(),data.end());
    }
    template<class T> void push(c::Op op,const T& value){push(op,0,0,std::as_bytes(std::span(&value,1)));}
    void program(uint32_t object,bool vertex){auto raw=shader(vertex);c::payload::Event e{};e.site.pc=vertex?0x824ED770:0x824ED588;e.result=object;e.shader_size=uint32_t(raw.size());
        std::vector<std::byte> data(sizeof(e));std::memcpy(data.data(),&e,sizeof(e));data.insert(data.end(),reinterpret_cast<std::byte*>(raw.data()),reinterpret_cast<std::byte*>(raw.data()+raw.size()));push(c::Op::observer,0,0,data);}
    void send(Device& device){device.record({commands,bytes});commands.clear();bytes.clear();}
};
std::vector<char> file_bytes(const std::filesystem::path& path) {std::ifstream file(path,std::ios::binary);CHECK(file.is_open());return {std::istreambuf_iterator<char>(file),{}};}
void warp() {
    Files files;
    auto ps=translate_hlsl(shader(false),{9});CHECK(ps.reflection.textures==std::vector<uint32_t>{0} && ps.reflection.samplers==std::vector<uint32_t>{0});
    const auto directory=files.root/"tap";
    Stream initial;
    std::vector<std::byte> memory(4096);
    auto solid=[&](uint8_t r,uint8_t g,uint8_t b){std::fill(memory.begin(),memory.end(),std::byte{});for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x){auto p=memory.data()+(y*64+x)*4;p[0]=std::byte(r);p[1]=std::byte(g);p[2]=std::byte(b);p[3]=std::byte{255};}};
    solid(255,0,0);bool race=false;
    Options options;options.window=options.vsync=false;options.warp=true;options.width=128;options.height=72;options.texture_diagnostics=true;options.deterministic=true;options.tap=directory.string()+",1;3-6;9-21";
    options.texture_reader=[&](uint32_t address,uint32_t length){CHECK(address==0x20000 && length<=memory.size());std::vector<std::byte> out(memory.begin(),memory.begin()+length);if(race){solid(0,255,0);race=false;}return out;};
    {
        Device device(options);Stream stream;stream.program(0x1000,true);stream.program(0x2000,false);
        std::array<std::byte,0x5E8C> shadow{};const auto put=[&](uint32_t at,uint32_t value){value=__builtin_bswap32(value);std::memcpy(shadow.data()+at,&value,4);};
        put(12872,0x1000);put(12868,0x2000);put(12616,0x71700000);put(12036,15);put(0x2938,0x10001);put(10572,0x43F);put(12720,0x7000);
        put(12832,std::bit_cast<uint32_t>(1280.0f));put(12836,std::bit_cast<uint32_t>(720.0f));put(12840,std::bit_cast<uint32_t>(1.0f));
        put(1152+95*8,0x10003);put(1156+95*8,36|2);
        const auto bind=[&](FetchWords words){for(unsigned i=0;i<6;++i)put(0x480+i*4,words[i]);stream.push(c::Op::device,0,0x71600000,shadow);};bind(fetch());
        const std::array<float,9> vertices{-.75f,-.75f,.25f,.75f,-.75f,.25f,0,.75f,.25f};auto span=std::as_bytes(std::span(vertices));std::vector<std::byte> be(span.begin(),span.end());swap_endian(be,4);stream.push(c::Op::bytes,0x10000,5,be);
        initial=stream;
        const auto draw=[&](uint64_t frame,std::array<uint8_t,3> rgb){Clear clear{};clear.flags=1;clear.color=0xFF000000;clear.clip={0,0,1280,720};device.clear(clear);
            stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});stream.send(device);device.end_frame(frame);device.drain();auto times=device.poll();CHECK(times.size()==1 && times[0].draws_submitted==1 && !times[0].shader_misses);
            const auto image=fixture_readback(device,false);const auto center=(size_t(image.height/2)*image.width+image.width/2)*4;
            for(unsigned i=0;i<3;++i)CHECK(std::abs(int(image.bgra[center+2-i])-rgb[i])<=1);return times[0].textures;};
        auto t=draw(1,{255,0,0});CHECK(t.uploads==1 && !t.read_races && !t.unknown_formats);
        t=draw(2,{255,0,0});CHECK(!t.uploads && t.cache_hits==1 && !t.read_bytes);
        solid(0,255,0);stream.push(c::Op::bytes,0x20000,5,memory);t=draw(3,{0,255,0});CHECK(t.uploads==1 && t.invalidations==1);
        stream.push(c::Op::lock,c::payload::Lock{{},0x7000,0xE001F000,784});t=draw(4,{255,255,255});CHECK(t.locked_reads==1 && t.white_substitutions==1 && !t.uploads && !t.read_bytes);
        solid(0,0,255);stream.push(c::Op::unlock,c::payload::Lock{{},0x7000,0,0});t=draw(5,{0,0,255});CHECK(t.uploads==1 && !t.locked_reads);
        c::payload::Event release{};release.site.pc=0x824F1F50;release.args[0]=0x7000;stream.push(c::Op::observer,release);t=draw(6,{0,0,255});CHECK(t.uploads==1 && t.invalidations==1);
        auto invalid=fetch();invalid[0]=(invalid[0]&~3u)|1u;bind(invalid);t=draw(7,{255,255,255});CHECK(t.white_substitutions==1 && !t.uploads && !t.read_bytes);
        bind(fetch());std::array<std::byte,52> destination{};auto dest_fetch=fetch();dest_fetch[1]=0xE001F000|6;
        for(unsigned i=0;i<6;++i){const auto word=__builtin_bswap32(dest_fetch[i]);std::memcpy(destination.data()+28+4*i,&word,4);}
        Clear blue{};blue.flags=1;blue.color=0xFF0000FF;blue.clip={0,0,1280,720};device.clear(blue);
        stream.push(c::Op::bytes,0x7000,0,destination);c::payload::Resolve resolve{};resolve.args[3]=0x7000;stream.push(c::Op::resolve,resolve);
        stream.send(device); // Resolve blue before draw() clears the source for the next pass.
        t=draw(8,{0,0,255});CHECK(t.uploads==0 && t.invalidations==1);
        solid(255,0,0);stream.push(c::Op::bytes,0x20000,5,memory);race=true;t=draw(9,{255,0,0});CHECK(t.read_races==1);
        stream.push(c::Op::bytes,0x20000,5,memory);t=draw(10,{0,255,0});CHECK(t.uploads==1 && !t.read_races);
        bind(fetch(63));t=draw(11,{255,255,255});CHECK(t.unknown_formats==1);
        auto cube=fetch();cube[5]=3u<<9;bind(cube);t=draw(12,{255,255,255});CHECK(t.unsupported_dimensions==1);
        auto mip=fetch();mip[4]=4u<<6;mip[5]|=2048;
        for(size_t i=0;i<memory.size();i+=4){memory[i]=memory[i+2]=std::byte{};memory[i+1]=memory[i+3]=std::byte{255};}
        stream.push(c::Op::bytes,0x20000,5,memory);bind(mip);t=draw(13,{0,255,0});CHECK(t.uploads==1 && !t.mip_fallbacks && !t.base_mip_binds && !t.white_substitutions);
        for(uint32_t code=18;code<=20;++code){std::fill(memory.begin(),memory.end(),std::byte{});const auto color=code==18?0:8;memory[color+1]=std::byte{0xF8};if(code==19)std::fill_n(memory.begin(),8,std::byte{255});if(code==20)memory[0]=std::byte{255};
            stream.push(c::Op::bytes,0x20000,5,memory);bind(fetch(code));t=draw(code-4,{255,0,0});CHECK(t.uploads==1 && !t.unknown_formats);}
        std::fill(memory.begin(),memory.end(),std::byte{64});auto r8=fetch(2);r8[3]=0xA00u<<1;stream.push(c::Op::bytes,0x20000,5,memory);bind(r8);t=draw(17,{128,128,128});CHECK(t.uploads==1);
        std::fill(memory.begin(),memory.end(),std::byte{});t=draw(18,{0,0,0});CHECK(t.movie_refreshes==1 && t.uploads==1);
        for(unsigned y=0;y<4;++y)for(unsigned x=0;x<4;++x){memory[(y*128+x)*2]=std::byte{0x0F};memory[(y*128+x)*2+1]=std::byte{0xF0};}
        stream.push(c::Op::bytes,0x20000,5,memory);bind(fetch(15));t=draw(19,{255,0,0});CHECK(t.uploads==1 && !t.unknown_formats);
        solid(255,0,0);stream.push(c::Op::bytes,0x20000,5,memory);auto bgra=fetch();bgra[3]=0x60Au<<1;bind(bgra);t=draw(20,{0,0,255});CHECK(t.uploads==1);
        bind(fetch());t=draw(21,{255,0,0});CHECK(t.uploads==1); // Same bytes, distinct swizzle view and cache key.
    }
    const auto input=directory/"stream.livetap";CHECK(std::filesystem::exists(input));
    CHECK(replay_live(input,files.root/"replay-a")==18);CHECK(replay_live(input,files.root/"replay-b")==18);
    size_t pngs=0;for(const auto& file:std::filesystem::directory_iterator(files.root/"replay-a")){CHECK(file_bytes(file.path())==file_bytes(files.root/"replay-b"/file.path().filename()));++pngs;}CHECK(pngs==36);FixtureCapture::directory(files.root/"replay-a");
    auto corrupt=file_bytes(input);CHECK(corrupt.size()>65);corrupt[64]^=1;
    const auto bad=files.root/"corrupt.livetap";{std::ofstream file(bad,std::ios::binary);file.write(corrupt.data(),corrupt.size());}rejects([&]{replay_live(bad,files.root/"corrupt");});
    // The debug fallback must bypass guest texture reads.
    options.tap.clear();options.debug=white_tex;options.texture_reader=[](uint32_t,uint32_t)->std::vector<std::byte>{throw std::runtime_error("white_tex read guest memory");};
    Device white(options);initial.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});initial.send(white);white.end_frame(1);white.drain();const auto times=white.poll();
    CHECK(times.size()==1 && times[0].draws_submitted==1 && times[0].textures.white_substitutions==1 && !times[0].textures.uploads && !times[0].textures.read_bytes);
    auto image=fixture_readback(white,false);const auto center=(size_t(image.height/2)*image.width+image.width/2)*4;
    CHECK(image.bgra[center]==255 && image.bgra[center+1]==255 && image.bgra[center+2]==255);
}
int main(int argc,char** argv) try {
    CHECK(argc==1 || ((argc==2 || argc==3) && std::string_view(argv[1])=="--warp"));FixtureCapture capture(argc==3?argv[2]:nullptr);formats();samplers();if(argc>=2)warp();return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
