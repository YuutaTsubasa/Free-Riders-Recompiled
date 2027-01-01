// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/l4d.h"
#include "live/texture_heap.h"
#include "live/texture_jobs.h"
#include "live/tap.h"
#include "live/state.h"
#include "live_l4_fixture.h"
#include "live_shader_fixture.h"
#include <fstream>
#include <iostream>
#include <random>

using namespace core::live;
using namespace sfr::shaders;
namespace c=core::capture;
#define CHECK(x) require(bool(x),#x)
template<class F> void rejects(F action){bool failed=false;try{action();}catch(const std::exception&){failed=true;}CHECK(failed);}
constexpr std::array formats{2u,4u,6u,12u,15u,18u,19u,20u,22u,23u,27u,28u,29u,30u,31u,32u};
TextureFetch fetch(uint32_t format,uint32_t width,uint32_t height,bool tiled,bool packed) {
    TextureFetch f{};f.type=2;f.format=format;f.width=width;f.height=height;f.depth=f.dimension=1;
    f.pitch=width;f.base=0x10000;f.mip=0x1000000;f.max_mip=13;f.swizzle=0x688;f.tiled=tiled;f.packed=packed;return f;
}
// HEAD's per-block size calculation, deliberately independent of the new arithmetic.
uint32_t reference_bytes(const TextureLayout& l) {
    uint64_t bytes=0;const auto blocks=(l.width+l.block_edge-1)/l.block_edge;
    if(l.tiled)for(uint32_t y=l.origin_y;y<l.origin_y+l.rows;++y)for(uint32_t x=l.origin_x;x<l.origin_x+blocks;++x)
        bytes=std::max(bytes,uint64_t(tiled_offset(x,y,l.pitch_blocks,l.block_bytes))+l.block_bytes);
    else bytes=(uint64_t(l.origin_y+l.rows-1)*l.pitch_blocks+l.origin_x+blocks)*l.block_bytes;
    return uint32_t((bytes+3)&~uint64_t(3));
}
void check_layout(const TextureFetch& f) {
    const auto levels=texture_mips(f);
    if(f.format==12 && (f.width&1)){CHECK(!levels);return;}
    uint64_t offset=0;
    const uint32_t shortest_log=std::min(std::bit_width(f.width-1),std::bit_width(f.height-1));
    const auto tail=f.packed?std::max(shortest_log,4u)-4:32u;
    const auto address=tail==0?f.base:f.mip;
    const auto last=std::min(std::max(f.min_mip,f.max_mip),uint32_t(std::bit_width(std::max(f.width,f.height))-1));
    // Packed-pair formats reject odd lower mip widths, too.
    for(uint32_t level=1;level<=last;++level)if(f.format==12 && (std::max(f.width>>level,1u)&1)){CHECK(!levels);return;}
    CHECK(levels && levels->size()==last+1);
    for(size_t level=0;level<levels->size();++level) {
        const auto& mip=(*levels)[level];CHECK(mip.layout.guest_bytes==reference_bytes(mip.layout));
        CHECK(mip.range.length==mip.layout.guest_bytes && mip.range.address==(level?address+offset:f.base));
        if(level && level<tail) {
            const auto padded_rows=((std::max(std::bit_ceil(f.height)>>level,1u)+mip.layout.block_edge-1)/mip.layout.block_edge+31)&~31u;
            offset+=(uint64_t(mip.layout.pitch_blocks)*padded_rows*mip.layout.block_bytes+4095)&~uint64_t(4095);
        }
    }
}
void layouts() {
    for(auto format:formats)for(bool tiled:{false,true})for(bool packed:{false,true})
        for(uint32_t width=1;width<=40;++width)for(uint32_t height=1;height<=40;++height) {
            auto f=fetch(format,width,height,tiled,packed);
            // Pair textures with mip chains are all rejected when their width reaches one.
            if(format==12)f.max_mip=0;
            check_layout(f);
        }
    std::mt19937 rng(0x4d1);
    for(unsigned trial=0;trial<1200;++trial) {
        auto f=fetch(formats[rng()%formats.size()],1+rng()%513,1+rng()%257,rng()%2,rng()%2);
        f.pitch=std::max(f.width,uint32_t(rng()%1024));if(f.format==12)f.max_mip=0;check_layout(f);
    }
    for(auto format:formats)for(auto extent:{63u,64u,65u,127u,128u,129u,511u,512u,1023u,2048u,8192u})
        for(bool tiled:{false,true})for(bool packed:{false,true})for(bool transpose:{false,true}) {
            auto f=fetch(format,transpose?3:extent,transpose?extent:3,tiled,packed);if(format==12)f.max_mip=0;check_layout(f);
        }
    for(auto format:formats)for(bool tiled:{false,true})for(bool packed:{false,true}) {
        for(auto dimension:{0u,2u,3u}){auto f=fetch(format,32,32,tiled,packed);f.dimension=dimension;CHECK(!texture_mips(f));}
        for(auto depth:{2u,6u,64u}){auto f=fetch(format,32,32,tiled,packed);f.depth=depth;CHECK(!texture_mips(f));}
        auto f=fetch(format,32,32,tiled,packed);f.stacked=true;CHECK(!texture_mips(f));
    }
    auto invalid=fetch(6,32,32,true,true);invalid.base=(512u<<20)-4;CHECK(!texture_mips(invalid));
}
void decodes(uint32_t flags=0) {
    TextureDecodeJobs jobs(flags);unsigned pending=0;
    std::mt19937 rng(0x4d2);
    for(auto format:formats)for(bool tiled:{false,true})for(bool packed:{false,true})
        for(auto extent:{std::pair{1u,1u},{2u,3u},{4u,4u},{8u,16u},{17u,9u},{32u,32u},{65u,33u},{128u,64u}}) {
            auto f=fetch(format,extent.first,extent.second,tiled,packed);if(format==12)f.max_mip=0;
            auto levels=texture_mips(f);if(!levels){CHECK(format==12 && (f.width&1));continue;}
            for(auto mip:*levels)for(uint32_t endian=0;endian<4;++endian) {
                const auto& l=mip.layout;std::vector<std::byte> source(l.guest_bytes);for(auto& b:source)b=std::byte(rng());
                auto check=[source=std::move(source),l,endian,seed=rng()] {
                    std::mt19937 rng(seed);
                    const auto old=texture_pixels(source,l,endian);const auto rows=l.decode_bc?l.height:l.rows;
                    CHECK(old.size()%rows==0);const auto row_bytes=uint32_t(old.size()/rows),pitch=(row_bytes+255)&~255u;
                    std::vector<std::byte> out(size_t(rows)*pitch+32,std::byte{0xCD});
                    // Uneven strips exercise BC blocks crossing upload allocation boundaries.
                    for(uint32_t first=0;first<rows;) {
                        const auto count=std::min(rows-first,1+rng()%7);
                        texture_decode(source,l,endian,std::span(out).subspan(size_t(first)*pitch,size_t(count)*pitch),pitch,first,count);first+=count;
                    }
                    for(uint32_t y=0;y<rows;++y) {
                        CHECK(!std::memcmp(out.data()+size_t(y)*pitch,old.data()+size_t(y)*row_bytes,row_bytes));
                        for(uint32_t b=row_bytes;b<pitch;++b)CHECK(out[size_t(y)*pitch+b]==std::byte{0xCD});
                    }
                    for(size_t b=size_t(rows)*pitch;b<out.size();++b)CHECK(out[b]==std::byte{0xCD});
                    rejects([&]{texture_decode({},l,endian,out,pitch,0,rows);});
                    rejects([&]{texture_decode(source,l,4,out,pitch,0,rows);});
                    rejects([&]{texture_decode(source,l,endian,out,row_bytes-1,0,rows);});
                    rejects([&]{texture_decode(source,l,endian,out,pitch,rows,1);});
                };
                if(flags) {
                    jobs.enqueue(std::move(check));
                    if(++pending==96){jobs.finish();pending=0;}
                } else check();
            }
        }
    jobs.finish();
}
void allocator() {
    constexpr uint64_t kb=65536;TextureHeapRanges ranges(16*kb);
    auto a=ranges.allocate(kb,kb),b=ranges.allocate(kb,4*kb);CHECK(a && b && a->offset==0 && b->offset==4*kb);
    ranges.release(*a,0,0);ranges.release(*b,0,0);CHECK(ranges.available()==16*kb);
    auto whole=ranges.allocate(16*kb,kb);CHECK(whole && !ranges.allocate(1,1));ranges.release(*whole,0,0);
    rejects([&]{ranges.release(*whole,0,0);});rejects([&]{ranges.allocate(1,3);});rejects([&]{ranges.allocate(0,1);});
    std::mt19937 rng(0x4d3);std::vector<TextureHeapRange> allocated;
    for(unsigned trial=0;trial<10000;++trial) {
        if(!allocated.empty() && rng()%2){const auto i=rng()%allocated.size();ranges.release(allocated[i],0,0);allocated.erase(allocated.begin()+i);}
        else if(auto r=ranges.allocate((1+rng()%8)*1024,1ull<<(rng()%17))) {
            for(auto live:allocated)CHECK(r->offset+r->size<=live.offset || live.offset+live.size<=r->offset);
            allocated.push_back(*r);
        }
        uint64_t used=0;for(auto r:allocated)used+=r.size;CHECK(used+ranges.available()==16*kb);
    }
    for(auto r:allocated)ranges.release(r,0,0);CHECK(ranges.allocate(16*kb,4*kb));
    TextureHeapRanges aligned(16ull<<20);auto msaa=aligned.allocate(4ull<<20,4ull<<20);CHECK(msaa && msaa->offset==0);
    TextureHeapRanges retired(kb);auto r=retired.allocate(kb,kb);CHECK(r);
    rejects([&]{retired.release(*r,7,6);});CHECK(!retired.allocate(kb,kb));
    retired.release(*r,7,7);auto reused=retired.allocate(kb,kb);CHECK(reused && reused->offset==r->offset);
}
// A sampled texture shader, matching the L2 fixture's guest instruction sequence.
std::vector<uint8_t> texture_shader() {
    auto b=live_fixture::fixture(false);b.resize(548);const auto put=[&](size_t at,uint32_t v){store_be32(b,at,v);};
    put(8,36);put(40,36);put(168,3u<<16);put(512,0x12001);put(524,0x10080001);put(528,0x0F1FF688);put(532,0x4000);put(536,0xF8000);put(544,0xE0000000);return b;
}
void warp(const char* path) {
    FixtureCapture transcript(path);const auto root=std::filesystem::path(path).parent_path()/(std::filesystem::path(path).stem().string()+"-burst");
    std::filesystem::create_directories(root);const auto tap=root/"tap";
    constexpr uint32_t count=96,base=0x20000,stride=0x4000;
    std::vector<std::byte> memory(size_t(count)*stride);
    const auto words=[&](uint32_t i) {const auto address=base+i*stride;
        return FetchWords{2u|(1u<<22)|(i%2?0x80000000u:0),address|6u|((i%4)<<6),3u|(3u<<13),0x688u<<1,2u<<6,(address+4096)|(1u<<9)};};
    const auto fill=[&](uint32_t frame){for(uint32_t i=0;i<count;++i) {
        auto bytes=std::span(memory).subspan(size_t(i)*stride,stride);
        for(size_t at=0;at<bytes.size();at+=4){bytes[at]=std::byte(32+frame*31);bytes[at+1]=std::byte(80+i);bytes[at+2]=std::byte{192};bytes[at+3]=std::byte{255};}
        texture_endian(bytes,i%4);
    }};
    Options options;options.window=options.vsync=false;options.warp=options.deterministic=options.texture_diagnostics=true;options.debug=0;options.width=128;options.height=72;
    options.tap=tap.string()+",1-3";
    options.texture_reader=[&](uint32_t address,uint32_t length){CHECK(address>=base && uint64_t(address-base)+length<=memory.size());return std::vector<std::byte>(memory.begin()+address-base,memory.begin()+address-base+length);};
    {
        Device device(options);device.prepare();live_fixture::Stream stream;stream.shader(0x1000,true);
        const auto raw=texture_shader();c::payload::Event event{};event.site.pc=0x824ED588;event.result=0x2000;event.shader_size=uint32_t(raw.size());
        std::vector<std::byte> shader(sizeof(event)+raw.size());std::memcpy(shader.data(),&event,sizeof(event));std::memcpy(shader.data()+sizeof(event),raw.data(),raw.size());stream.push(c::Op::observer,0,0,shader);
        std::array<std::byte,0x5E8C> shadow{};
        const auto put=[&](uint32_t at,uint32_t value){value=__builtin_bswap32(value);std::memcpy(shadow.data()+at,&value,4);};
        put(12872,0x1000);put(12868,0x2000);put(12616,0x71700000);put(12036,15);put(0x2938,0x10001);put(10572,0x43F);put(12720,0x7000);
        put(12832,std::bit_cast<uint32_t>(1280.f));put(12836,std::bit_cast<uint32_t>(720.f));put(12840,std::bit_cast<uint32_t>(1.f));
        put(1152+95*8,0x10003);put(1156+95*8,36|2);
        const std::array<float,9> triangle{-.75f,-.75f,.25f,.75f,-.75f,.25f,0,.75f,.25f};const auto v=std::as_bytes(std::span(triangle));std::vector<std::byte> be(v.begin(),v.end());swap_endian(be,4);stream.push(c::Op::bytes,0x10000,5,be);
        for(uint64_t frame=1;frame<=3;++frame) {
            fill(uint32_t(frame));Clear clear;clear.flags=1;clear.color=0xff000000;clear.clip={0,0,1280,720};device.clear(clear);
            if(frame>1)stream.push(c::Op::bytes,base,5,memory);
            for(uint32_t i=0;i<count;++i) {
                const auto w=words(i);for(unsigned n=0;n<6;++n)put(0x480+n*4,w[n]);stream.push(c::Op::device,0,0x71600000,shadow);
                stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});
            }
            stream.send(device);device.end_frame(frame,0,0,true);device.drain();const auto times=device.poll();CHECK(times.size()==1);
            const auto& t=times[0];CHECK(t.draws_submitted==count && t.textures.uploads==count && t.texture_work.tex_new==count);
            CHECK(!t.textures.read_races && !t.textures.read_failures && !t.textures.unknown_formats && !t.textures.white_substitutions);
            CHECK(t.tex1_work.tex_parallel_jobs==((tex1_config()&tex1_parallel)?count:0));
            CHECK(t.tex1_work.tex_early_jobs==((tex1_config()&tex1_early)?count:0));
            if(l4d_config()&l4d_placed)CHECK(t.texture_work.tex_placed==count && !t.texture_work.tex_committed_fallback && t.texture_work.tex_heap_chunks>=2);
            else CHECK(!t.texture_work.tex_placed && !t.texture_work.tex_heap_bytes);
            const auto image=fixture_readback(device,false);const auto at=(size_t(image.height/2)*image.width+image.width/2)*4;
            // The fixture shader writes twice the sampled texel (blue/green saturate); red tracks the per-frame texture fill.
            CHECK(image.bgra[at]==255 && image.bgra[at+1]==255 && std::abs(int(image.bgra[at+2])-int(2*(32+frame*31)))<=1);
            for(bool native:{false,true})for(auto& [number,image]:device.take_dumps(native))write_png(root/("frame-"+std::to_string(number)+(native?"-native":"")+".png"),image);
        }
    }
    CHECK(replay_live(tap/"stream.livetap",root/"replay")==3);
    for(const auto& file:std::filesystem::directory_iterator(root))if(file.path().extension()==".png") {
        const auto read=[](const auto& path){std::ifstream in(path,std::ios::binary);CHECK(in.is_open());return std::vector<char>((std::istreambuf_iterator<char>(in)),{});};
        CHECK(read(file.path())==read(root/"replay"/file.path().filename()));
    }
    FixtureCapture::directory(root/"replay");
}
int main(int argc,char** argv) try {
    if(argc==2 && std::string_view(argv[1])=="--tex1"){decodes(tex1_config());return 0;}
    if(argc==3 && std::string_view(argv[1])=="--warp"){warp(argv[2]);return 0;}
    if(argc==4 && std::string_view(argv[1])=="--replay"){CHECK(replay_live(argv[2],argv[3])==3);return 0;}
    CHECK(argc==1);CHECK(l4d_flags("all")==7 && !l4d_flags("none") && !l4d_flags("off"));
    CHECK(l4d_flags("layout,decode,placed,parallel")==15 && l4d_flags("parallel")==8);
    for(auto text:{"","layout,","all,decode","unknown","off,placed"})rejects([&]{l4d_flags(text);});
    layouts();decodes();allocator();std::cout<<"L4D CPU checks passed\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
