// SPDX-License-Identifier: GPL-3.0-or-later
// CORE_MSAA on the WARP device. A quad's right edge crosses one pixel over 64 rows, so every sub-pixel position occurs:
// the resolved colour counts the covered samples and the resolved depth shows what sample 0 holds.
#include "live/surface.h"
#include "live/device.h"
#include "live/gfx_options.h"
#include "shaders/shadow_gate.h"
#include "live/pso_manifest.h"
#include "live/state.h"
#include "live/tap.h"
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <set>

using namespace core::live;
namespace c=core::capture;
#define CHECK(x) require(bool(x),#x)
constexpr uint32_t side=64;
constexpr float near_z=.25f,far_z=.75f;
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
float value(std::span<const std::byte> b,size_t at=0){float f;std::memcpy(&f,b.data()+at,4);return f;}
std::vector<uint8_t> shader(bool vertex,bool sampled=false) {
    std::vector<uint8_t> b(512+(vertex || sampled?36:24));auto bytes=std::as_writable_bytes(std::span(b));
    const auto w=[&](uint32_t at,uint32_t v){put(bytes,at,v);};
    w(0,0x102a1100|uint32_t(vertex));w(4,512);w(8,uint32_t(b.size()-512));w(16,128);w(24,36);w(40,uint32_t(b.size()-512));w(64,1);
    w(128,160);w(132,28);w(136,28);w(144,vertex?0:1);w(148,32);
    if(!vertex){w(164,80);w(168,(sampled?3u:2u)<<16);w(172,1u<<16);w(176,120);b[212]='s';}
    w(512,vertex || sampled?0x12001:0x1001);w(516,0x2000);
    if(vertex){w(524,(31u<<20)|(2u<<25));w(528,(57u<<16)|0xA88);w(532,3);w(536,0xF803E);w(544,0xE0000000);}
    // Sampled: r1=0 plus a two-texel offset reads the texture's interior, and MAX r0,r0 keeps what it fetched.
    else if(sampled){w(524,0x10080021);w(528,0x0F1FF688);w(532,0x844000);w(536,0xF8000);w(544,0xE2000000);}
    else {w(524,0xF8000);w(532,0);}return b;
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
    uint64_t frame=0;
    uint32_t write_mask=15; // The test pixel shader writes white; passes tell themselves apart by channel.
    explicit Fixture(uint32_t level,uint32_t limit=~0u,std::optional<uint32_t> interp={},uint32_t guest_width=1280,std::string tap={},uint32_t transparency=0) {
        options.window=options.vsync=false;options.warp=true;options.debug=0;options.width=64;options.height=36;
        options.scale_x=options.scale_y=1;options.msaa=level;options.msaa_limit=limit;options.interp=interp.value_or(0);options.deterministic=options.interp.value_or(0)!=0;options.guest_width=guest_width;options.tap=std::move(tap);options.transparency_aa=transparency;
        options.texture_reader=[&](uint32_t base,uint32_t length){auto& b=memory[base];if(b.size()<length)b.resize(length);return std::vector<std::byte>(b.begin(),b.begin()+length);};
        options.texture_writer=[&](uint32_t base,uint64_t,std::span<const std::byte> bytes){memory[base]={bytes.begin(),bytes.end()};};
        device=std::make_unique<Device>(options);
        put(shadow,0x2938,0x10001);
        put(shadow,12832,std::bit_cast<uint32_t>(float(side)));put(shadow,12836,std::bit_cast<uint32_t>(float(side)));put(shadow,12844,std::bit_cast<uint32_t>(1.0f));
    }
    void snapshot() {stream.push(c::Op::device,0,0x71600000,shadow);for(auto& [handle,h]:headers)stream.push(c::Op::bytes,handle,0,h);}
    void bind(uint32_t handle,std::array<std::byte,48> header,bool depth=false) {
        headers[handle]=header;put(shadow,depth?12632:12616,handle);snapshot();
    }
    // The native pair; mode is the guest's sample word (0 one sample, 1 two).
    void native(uint32_t mode=1) {put(shadow,0x35CC,mode);put(shadow,12616,0x71700000);put(shadow,12632,0x71701000);snapshot();}
    void clear(uint32_t flags,uint32_t color,float depth=far_z,uint32_t stencil=0xA7,const Rect* rect=nullptr) {
        snapshot();if(rect){std::array<std::byte,16> bytes{};put(bytes,0,uint32_t(rect->left));put(bytes,4,uint32_t(rect->top));put(bytes,8,uint32_t(rect->right));put(bytes,12,uint32_t(rect->bottom));stream.push(c::Op::bytes,0xA000,0,bytes);}
        stream.push(c::Op::clear,c::payload::Clear{{},0x71600000,rect?1u:0u,rect?0xA000u:0u,flags,color,stencil,std::bit_cast<uint64_t>(double(depth))});stream.send(*device);
    }
    FetchWords resolve(uint32_t code,uint32_t flags=0,uint32_t width=side,uint32_t height=side) {
        auto words=fetch(code,width,height,true,code==4 || (code>=27 && code<=32)?1:2);snapshot();std::array<std::byte,52> header{};
        words[1]=(words[1]&4095)|0xE001F000;for(unsigned i=0;i<6;++i)put(header,28+i*4,words[i]);stream.push(c::Op::bytes,0xB000,0,header);
        c::payload::Resolve r{};r.args[1]=flags;r.args[3]=0xB000;
        stream.push(c::Op::resolve,r);stream.send(*device);words[1]=(words[1]&4095)|0x20000;return words;
    }
    void front() {snapshot();c::payload::Resolve r{};r.args[3]=0x71702000;stream.push(c::Op::resolve,r);stream.send(*device);}
    std::vector<std::byte> pixels(const FetchWords& words) {
        auto f=texture_fetch(words);const auto layout=texture_layout(f);CHECK(layout);device->readback_memory(0x20000,layout->guest_bytes);
        return texture_pixels(memory[0x20000],*layout,f.endian);
    }
    uint8_t stencil_at(const FetchWords& words,uint32_t x,uint32_t y) {
        auto f=texture_fetch(words);const auto layout=texture_layout(f);CHECK(layout);auto raw=memory[0x20000];texture_endian(raw,f.endian);
        return uint8_t(raw[tiled_offset(x,y,layout->pitch_blocks,4)]);
    }
    Timing finish(){device->end_frame(++frame);device->drain();auto times=device->poll();CHECK(times.size()==1);return times[0];}
    void quad(std::array<float,12> vertices) {
        auto bytes=std::as_bytes(std::span(vertices));std::vector<std::byte> be(bytes.begin(),bytes.end());swap_endian(be,4);stream.push(c::Op::bytes,0x10000,5,be);
    }
    // Past the viewport on the other sides: the guest half-pixel offset moves everything half a pixel.
    void full(float z=near_z,float width=float(side)) {const float r=2*width/side-1;quad({-2,-2,z,r,-2,z,-2,2,z,r,2,z});}
    // Covers everything left of an edge that moves one pixel, x to x+1, between the first and the last row.
    void slanted(float x=20,float z=near_z) {quad({-2,-2,z,2*(x-.5f)/side-1,-2,z,-2,2,z,2*(x+1.5f)/side-1,2,z});}
    void draw(float color=1,const FetchWords* sampled=nullptr) {
        for(bool vertex:{true,false}) {
            const auto raw=shader(vertex,!vertex && sampled);c::payload::Event e{};e.site.pc=vertex?0x824ED770:0x824ED588;e.result=vertex?0x1000:0x2000;e.shader_size=uint32_t(raw.size());
            std::vector<std::byte> payload(sizeof(e)+raw.size());std::memcpy(payload.data(),&e,sizeof(e));std::memcpy(payload.data()+sizeof(e),raw.data(),raw.size());stream.push(c::Op::observer,0,0,payload);
        }
        put(shadow,12872,0x1000);put(shadow,12868,0x2000);put(shadow,12036,write_mask);put(shadow,10572,0x43F);
        put(shadow,1152+95*8,0x10003);put(shadow,1156+95*8,48|2);
        for(unsigned i=0;i<4;++i)put(shadow,6016+i*4,std::bit_cast<uint32_t>(color));
        if(sampled)for(unsigned i=0;i<6;++i)put(shadow,0x480+i*4,(*sampled)[i]);
        snapshot();stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,6,0,4,0,0,0,0,0});stream.send(*device);
    }
};
constexpr uint32_t depth_always=0x76,depth_less=0x16; // Depth on and written, compared ALWAYS or LESS.
std::vector<PipelineKey> recorded(const std::filesystem::path& path) {
    const auto m=read_manifest(path);return {m.keys.begin(),m.keys.end()};
}
// Sample 0's place among a pixel's samples from the left, in the standard patterns.
constexpr uint32_t sample_zero_rank(uint32_t level) {return level==8?5:level==4?2:2;}
std::array<std::vector<uint32_t>,2> edge_rows(std::span<const std::byte> pixels,uint32_t level) {
    std::array<std::vector<uint32_t>,2> rows; // [0]: x of the partial pixel or ~0u, [1]: covered samples there
    for(uint32_t y=0;y<side;++y) {
        uint32_t partial=~0u,covered=0;
        for(uint32_t x=0;x<side;++x) {
            const auto v=uint32_t(pixels[(y*side+x)*4+1]);if(v==0 || v==255)continue;
            CHECK(partial==~0u && level>1);partial=x;
            covered=(v*level+127)/255;
            CHECK(covered && covered<level && std::abs(int(v)-int(covered*255/level))<=2);
        }
        // Left of the edge is covered, right of it is not, whatever the partial pixel says.
        CHECK(pixels[(y*side)*4+1]==std::byte{255} && pixels[(y*side+side-1)*4+1]==std::byte{});
        rows[0].push_back(partial);rows[1].push_back(covered);
    }
    return rows;
}
void pass_at_each_level(uint32_t level,bool native) {
    Fixture f(level);CHECK(f.device->options().msaa_used==level);
    if(native)f.native();else {f.bind(0x9000,surface(0,side,side,0,1));f.bind(0x9200,surface(1,side,side,100,1,true),true);}
    f.clear(0x31,0xFF000000);
    f.write_mask=2;put(f.shadow,10548,depth_always);f.slanted();f.draw();put(f.shadow,10548,0);
    // Colour first: the depth resolve below must not depend on it.
    const auto colors=f.pixels(f.resolve(6));const auto rows=edge_rows(colors,level);
    std::set<uint32_t> counts;for(auto n:rows[1])if(n)counts.insert(n);
    CHECK(counts.size()==(level?level-1:0)); // Every coverage count of the level occurs along the edge.
    f.stream.push(c::Op::mapping,0,2,{});
    const auto words=f.resolve(23,0x14);const auto depth=f.pixels(words);
    for(uint32_t y=0;y<side;++y)for(uint32_t x=0;x<side;++x) {
        const auto z=value(depth,(y*side+x)*4);CHECK(z==near_z || z==far_z); // Never an average of the two.
        CHECK(f.stencil_at(words,x,y)==0xA7);
        if(x==rows[0][y])CHECK((z==near_z)==(rows[1][y]>=sample_zero_rank(level)));
    }
    // Per-sample depth: behind the first quad, a second one only reaches the samples the first left open.
    f.stream.push(c::Op::mapping,0,2,{});
    f.write_mask=1;put(f.shadow,10548,depth_less);f.full(.5f);f.draw();put(f.shadow,10548,0);
    const auto layered=f.pixels(f.resolve(6));
    for(uint32_t y=0;y<side;++y) {
        CHECK(layered[y*side*4]==std::byte{} && layered[(y*side+side-1)*4]==std::byte{255});
        const auto x=rows[0][y];if(x==~0u)continue;
        CHECK(std::abs(int(layered[(y*side+x)*4])-int((level-rows[1][y])*255/level))<=2);
    }
    // Depth read again sees the second quad's writes.
    f.stream.push(c::Op::mapping,0,2,{});const auto again=f.pixels(f.resolve(23,0x14));
    CHECK(value(again,(4*side+2)*4)==near_z && value(again,(4*side+side-1)*4)==.5f);
    const auto t=f.finish();CHECK(t.draws_submitted==2 && !t.targets.unknown_resolve_recipes && !t.targets.reinterpret_copies);
    // The surface reaches the screen with the same edge (native) or stays out of it.
    if(native) {
        const auto image=f.device->readback(false);std::set<int> edge;
        for(uint32_t y=0;y<side;++y)for(uint32_t x=0;x<side;++x)if(const int v=image.bgra[(y*image.width+x)*4+1];v!=255 && v!=0)edge.insert(v);
        CHECK(level?!edge.empty():edge.empty());
    }
}
void default_level_ignores_guest_samples(const std::filesystem::path& root) {
    // CORE_MSAA=0 rasterizes the guest's 2x word at one sample, in one-sample keys.
    const auto record=root/"zero.record";_putenv_s("CORE_LIVE_PSO_RECORD",record.string().c_str());
    {
        Fixture f(0);CHECK(!f.device->options().msaa_used);f.native();f.clear(0x31,0xFF000000);
        put(f.shadow,10548,depth_always);f.slanted();f.draw();put(f.shadow,10548,0);
        edge_rows(f.pixels(f.resolve(6)),1);f.finish();
    }
    _putenv_s("CORE_LIVE_PSO_RECORD","");
    const auto keys=recorded(record);CHECK(!keys.empty());for(const auto& k:keys)CHECK(k.samples==1);
}
void only_guest_multisampled_passes(const std::filesystem::path& root) {
    const auto record=root/"targets.record";_putenv_s("CORE_LIVE_PSO_RECORD",record.string().c_str());
    {
        Fixture f(4);
        // The post-process chain: the guest marks it 2x, but no depth surface goes with it.
        f.bind(0x9000,surface(0,side,side,0,1));f.clear(1,0xFF000000);f.slanted();f.draw();
        edge_rows(f.pixels(f.resolve(6)),1);f.stream.push(c::Op::mapping,0,2,{});
        // A shadow pass: the guest asks one sample for colour and depth.
        f.bind(0x9000,surface(0,side,side,0,0));f.bind(0x9200,surface(1,side,side,100,0,true),true);f.clear(0x31,0xFF000000);
        put(f.shadow,10548,depth_always);f.slanted();f.draw();put(f.shadow,10548,0);
        edge_rows(f.pixels(f.resolve(6)),1);f.finish();
    }
    _putenv_s("CORE_LIVE_PSO_RECORD","");
    const auto keys=recorded(record);CHECK(keys.size()>=2);for(const auto& k:keys)CHECK(k.samples==1);
}
void colour_clear_survives_promotion() {
    // A colour-only clear comes before the depth surface takes part: the pass still starts from it.
    for(uint32_t level:{2u,8u}) {
        Fixture f(level);f.bind(0x9000,surface(0,side,side,0,1));f.bind(0x9200,surface(1,side,side,100,1,true),true);
        f.clear(1,0xFF003000);f.clear(0x30,0);
        put(f.shadow,10548,depth_always);f.full(near_z,16);f.draw();put(f.shadow,10548,0);
        const auto p=f.pixels(f.resolve(6));
        CHECK(p[(8*side+8)*4+1]==std::byte{255} && p[(8*side+40)*4+1]==std::byte{0x30});
        f.finish();
    }
}
std::vector<std::byte> aliased_bytes(uint32_t level) {
    std::vector<std::byte> out;
    const auto append=[&](std::span<const std::byte> b){out.insert(out.end(),b.begin(),b.end());};
    // Colour written at the guest's 2x, read through a 1x header of the same tiles: rows double in the guest's own addressing.
    const Rect top{0,0,int32_t(side),8};
    {
        Fixture f(level);f.bind(0x9000,surface(0,side,side,0,1));f.bind(0x9200,surface(1,side,side,100,1,true),true);
        f.clear(0x31,0xFF0000FF);f.clear(1,0xFFFF0000,far_z,0,&top);
        f.bind(0x9000,surface(0,side,side,0,0));
        const auto p=f.pixels(f.resolve(6));append(p);
        CHECK(p[(4*side+4)*4]==std::byte{255} && p[(15*side+4)*4]==std::byte{255} && p[(16*side+4)*4+2]==std::byte{255});
        CHECK(f.finish().targets.reinterpret_copies>=1);
    }
    // Colour read over a depth surface's tiles: its stencil is the low byte in the guest's EDRAM layout.
    {
        Fixture f(level);f.bind(0x9000,surface(0,side,side,0,1));f.bind(0x9200,surface(1,side,side,100,1,true),true);
        f.clear(0x30,0,.25f,0x5B);
        f.bind(0x9000,surface(0,side,side,100,1));
        const auto p=f.pixels(f.resolve(6));append(p);CHECK(p[(20*side+20)*4]==std::byte{0x5B});
        CHECK(f.finish().targets.reinterpret_copies>=1);
    }
    // The same format on both sides takes the copy path instead of a blit.
    {
        Fixture f(level);f.bind(0x9000,surface(7,side,side,0,1));f.bind(0x9200,surface(1,side,side,200,1,true),true);f.clear(0x31,0xFF003000);
        append(f.pixels(f.resolve(32)));CHECK(f.finish().targets.resolve_copies==1);
    }
    // A multisampled surface and a one-sample one of the same size hold different tiles side by side.
    {
        Fixture f(level);f.bind(0x9000,surface(0,side,side,0,1));f.bind(0x9200,surface(1,side,side,100,1,true),true);f.clear(0x31,0xFF00FF00);
        f.bind(0x9000,surface(0,side,side,200,0));f.bind(0x9200,surface(1,side,side,300,0,true),true);f.clear(0x31,0xFF0000FF);
        put(f.shadow,10548,depth_always);f.full();f.draw();put(f.shadow,10548,0);
        auto p=f.pixels(f.resolve(6));append(p);CHECK(p[(4*side+4)*4+1]==std::byte{255} && p[(4*side+4)*4]==std::byte{255});
        f.stream.push(c::Op::mapping,0,2,{});f.bind(0x9000,surface(0,side,side,0,1));f.bind(0x9200,surface(1,side,side,100,1,true),true);
        p=f.pixels(f.resolve(6));append(p);CHECK(p[(4*side+4)*4]==std::byte{} && p[(4*side+4)*4+1]==std::byte{255});
        f.finish();
    }
    return out;
}
uint32_t green_at(const Image& image,uint32_t x,uint32_t y) {return image.bgra[(y*image.width+x)*4+1];}
void native_word_switches(uint32_t level) {
    // The menu's 1x image goes into the 2x pass that follows, and back again: nothing is lost either way.
    Fixture f(level);f.native(0);f.clear(1,0xFF003000);
    f.native(1);put(f.shadow,10548,0);f.write_mask=2;f.full(near_z,16);f.draw();
    f.native(0);f.write_mask=1;f.full(near_z,8);f.draw();
    f.finish();const auto image=f.device->readback(false);
    const auto red_at=[&](uint32_t x,uint32_t y){return image.bgra[(y*image.width+x)*4+2];};
    CHECK(red_at(3,4)==255 && green_at(image,3,4)==255); // 1x over 2x
    CHECK(red_at(12,4)==0 && green_at(image,12,4)==255); // 2x alone
    CHECK(red_at(40,4)==0 && green_at(image,40,4)==0x30); // The 1x clear, carried through the 2x surface.
}
void front_buffer_resolve(uint32_t level) {
    // A front-buffer copy from a 2x EDRAM surface lands in the 1x native image, and the 2x native surface continues over it.
    Fixture f(level);f.native();f.clear(0x31,0xFF000000);
    f.bind(0x9000,surface(0,side,side,0,1));f.bind(0x9200,surface(1,side,side,100,1,true),true);f.clear(0x31,0xFF003000);
    f.front();
    f.native();put(f.shadow,10548,0);f.full(near_z,16);f.draw();f.finish();
    const auto image=f.device->readback(false);
    CHECK(green_at(image,4,4)==255 && green_at(image,40,4)==0x30);
}
// Writes without a draw reach the next reader too, and what is shown at the end of a frame is the multisampled image.
void clears_reach_readers(uint32_t level,bool native) {
    Fixture f(level);
    if(native)f.native();else {f.bind(0x9000,surface(0,side,side,0,1));f.bind(0x9200,surface(1,side,side,100,1,true),true);}
    const auto green=[&](const FetchWords& words){const auto p=f.pixels(words);f.stream.push(c::Op::mapping,0,2,{});return p[(30*side+30)*4+1];};
    const auto depth=[&](const FetchWords& words){const auto p=f.pixels(words);f.stream.push(c::Op::mapping,0,2,{});return value(p,(30*side+30)*4);};
    f.clear(0x31,0xFF000000);CHECK(green(f.resolve(6))==std::byte{});
    f.clear(1,0xFF003000);CHECK(green(f.resolve(6))==std::byte{0x30});
    f.clear(0x30,0,.5f,0x11);{const auto words=f.resolve(23,0x14);CHECK(depth(words)==.5f && f.stencil_at(words,30,30)==0x11);}
    // A resolve's own clears: the first read still gets the old image, the next one the cleared.
    CHECK(green(f.resolve(6,0x100))==std::byte{0x30});CHECK(green(f.resolve(6))==std::byte{});
    CHECK(green(f.resolve(6,0x200))==std::byte{});CHECK(depth(f.resolve(23,0x14))==0);
    f.finish();
}
void frame_end_reaches_screen(uint32_t level) {
    Fixture f(level);put(f.shadow,12832,std::bit_cast<uint32_t>(1280.0f));put(f.shadow,12836,std::bit_cast<uint32_t>(720.0f));
    f.native();f.clear(1,0xFF00FF00);f.finish();
    CHECK(green_at(f.device->readback(true),32,18)==255);
}
void step_down() {
    static_assert(msaa_step_down(8,2|4|8)==8 && msaa_step_down(8,2|4)==4 && msaa_step_down(8,2)==2 && msaa_step_down(4,2|8)==2 && msaa_step_down(2,4|8)==0 && msaa_step_down(0,14)==0);
    {
        Fixture f(0);const auto supported=f.device->options().msaa_supported;CHECK(!(supported&~14u));
        std::cout<<"WARP supported levels mask "<<supported<<std::endl;CHECK(supported&2);
    }
    for(const auto [limit,used]:{std::pair{2u|4u,4u},std::pair{2u,2u},std::pair{0u,0u}}) {
        Fixture f(8,limit);CHECK(f.device->options().msaa_used==used && f.device->options().msaa==8);
        f.native();f.clear(0x31,0xFF000000);put(f.shadow,10548,depth_always);f.slanted();f.draw();put(f.shadow,10548,0);
        const auto rows=edge_rows(f.pixels(f.resolve(6)),used?used:1);
        std::set<uint32_t> counts;for(auto n:rows[1])if(n)counts.insert(n);CHECK(counts.size()==(used?used-1:0));
        f.finish();
    }
}
void key_rewriting(const std::filesystem::path& root) {
    PipelineKey k{};k.vs=1;k.ps=2;k.vs_options=9;k.ps_options=9;k.topology=3;k.formats[0]=87;k.write_mask[0]=15;k.depth_format=20;k.samples=2;k.sanitize();
    auto one=k;one.samples=1;one.ps=3;
    PsoManifest m;m.generation=7;m.add(k,pso_boot);m.add(one,pso_boot);m.add(CopyKey{87,0},pso_boot);
    for(uint32_t level:{2u,4u,8u}) {
        const auto r=pso_manifest_for_level(m,level);CHECK(r.keys.size()==2 && r.copies.size()==1 && r.generation==7);
        auto expected=k;expected.samples=level;CHECK(r.keys.contains(expected) && r.keys.contains(one));
        CHECK(*pso_key_for_level(one,level)==one);
    }
    // Off: draws never asked for a multisampled key, and a catalog's are not compiled.
    const auto off=pso_manifest_for_level(m,1);CHECK(off.keys.size()==1 && off.keys.contains(one) && off.copies.size()==1);
    CHECK(!pso_key_for_level(k,1));
    // Manifests carry every level; others are still invalid.
    for(uint32_t level:{1u,2u,4u,8u}) {
        PsoManifest round;auto key=k;key.samples=level;round.add(key,pso_boot);PsoManifest out;std::string reason;
        CHECK(decode_manifest(encode_manifest(round),out,reason) && out.keys.contains(key));
    }
    for(uint32_t level:{0u,3u,16u}) {
        PsoManifest round;auto key=k;key.samples=level;round.add(key,pso_boot);bool rejected=false;
        try {encode_manifest(round);}catch(const std::exception&){rejected=true;}CHECK(rejected);
    }
    // The catalog run, then a run at another level from that catalog: its keys are ready at boot, nothing is a gap.
    const auto record=root/"catalog.record",catalog=root/"catalog.manifest",gaps=root/"catalog.gaps",local=root/"catalog.local";
    _putenv_s("CORE_LIVE_PSO_RECORD",record.string().c_str());
    const auto pass=[](Fixture& f){f.native();f.clear(0x31,0xFF000000);put(f.shadow,10548,depth_always);f.slanted();f.draw();put(f.shadow,10548,0);};
    {Fixture f(2);pass(f);f.finish();}
    _putenv_s("CORE_LIVE_PSO_RECORD","");
    const auto recorded_keys=recorded(record);CHECK(!recorded_keys.empty());for(const auto& key:recorded_keys)CHECK(key.samples==2);
    write_pso_file(catalog,encode_manifest(read_manifest(record)));
    _putenv_s("CORE_PSO_MANIFEST_SHIPPED",catalog.string().c_str());_putenv_s("CORE_PSO_GAP_FILE",gaps.string().c_str());_putenv_s("CORE_PSO_MANIFEST",local.string().c_str());
    for(uint32_t level:{4u,2u,8u}) {
        std::filesystem::remove(gaps);std::filesystem::remove(local);
        {
            Fixture f(level);f.device->prepare();pass(f);const auto t=f.finish();
            CHECK(t.draws_submitted==1 && !t.pso_misses);
        }
        const auto listed=read_manifest(gaps);CHECK(listed.keys.empty());
    }
    // Before the catalog exists a miss compiles on demand and goes to the gap file, at the running level.
    _putenv_s("CORE_PSO_MANIFEST_SHIPPED","off");std::filesystem::remove(gaps);std::filesystem::remove(local);
    {Fixture f(4);f.device->prepare();pass(f);const auto t=f.finish();CHECK(t.draws_submitted==1 && t.pso_misses==1);}
    const auto missed=read_manifest(gaps);CHECK(missed.keys.size()==1 && missed.keys.begin()->samples==4);
    // CORE_MSAA=0 with a catalog in place: nothing multisampled compiles, and the local manifest keeps its keys.
    _putenv_s("CORE_PSO_MANIFEST_SHIPPED",catalog.string().c_str());std::filesystem::remove(gaps);std::filesystem::remove(local);
    {Fixture f(0);f.device->prepare();pass(f);const auto t=f.finish();CHECK(t.draws_submitted==1 && t.pso_misses==1 && t.pso_count==1);}
    _putenv_s("CORE_PSO_MANIFEST_SHIPPED","off");_putenv_s("CORE_PSO_GAP_FILE",(root/"gaps.txt").string().c_str());_putenv_s("CORE_PSO_MANIFEST",(root/"manifest").string().c_str());
}
// The race's own resolves: a whole 880x720 request of the widened native pair takes the whole buffer, and a guest Lock
// squeezes it back to the title's width. The left half is drawn, so the guest bytes do not depend on the level.
std::array<std::vector<std::byte>,2> wide_resolves(uint32_t level) {
    constexpr uint32_t logical=2560,race=1762;
    Fixture f(level,~0u,{},logical);f.device->resize(race,720);
    put(f.shadow,12832,std::bit_cast<uint32_t>(float(race)));put(f.shadow,12836,std::bit_cast<uint32_t>(720.0f));put(f.shadow,0x35BC,race);put(f.shadow,0x35C0,720);
    f.native();f.clear(0x31,0xFF000000);
    put(f.shadow,10548,depth_always);f.quad({-2,-2,near_z,0,-2,near_z,-2,2,near_z,0,2,near_z});f.draw();put(f.shadow,10548,0);
    const auto color=f.pixels(f.resolve(6,0,880,720));f.stream.push(c::Op::mapping,0,2,{});
    const auto words=f.resolve(23,0x14,880,720);const auto depth=f.pixels(words);
    CHECK(color[(100*880+200)*4+1]==std::byte{255} && color[(100*880+660)*4+1]==std::byte{});
    CHECK(value(depth,(100*880+200)*4)==near_z && value(depth,(100*880+660)*4)==far_z && f.stencil_at(words,660,100)==0xA7);
    return {color,depth};
}
// CORE_LIVE_DUMP_RESOLVES reads the sources through the same one-sample images, and a tap replays at the level it recorded.
void dumps_and_taps(const std::filesystem::path& root) {
    const auto read=[](const auto& path){std::ifstream file(path,std::ios::binary);CHECK(file.is_open());return std::vector<char>{std::istreambuf_iterator<char>(file),{}};};
    const auto dumped=[&](const std::filesystem::path& directory){_putenv_s("CORE_FRAME_DUMP",(directory.string()+",1").c_str());_putenv_s("CORE_LIVE_DUMP_RESOLVES","1");};
    const auto clear_native=[](Fixture& f) {
        // Source dumps cover 1280x720, including pixels outside the fixture's 64x64 viewport.
        put(f.shadow,12832,std::bit_cast<uint32_t>(float(f.options.guest_width)));put(f.shadow,12836,std::bit_cast<uint32_t>(720.0f));
        f.native();f.clear(0x31,0xFF000000);
        put(f.shadow,12832,std::bit_cast<uint32_t>(float(side)));put(f.shadow,12836,std::bit_cast<uint32_t>(float(side)));
    };
    for(uint32_t level:{0u,4u}) {
        const auto base=root/("dump-"+std::to_string(level));dumped(base/"direct");
        {
            Fixture f(level,~0u,{},1280,(base/"tap").string()+",1");clear_native(f);
            put(f.shadow,10548,depth_always);f.slanted();f.draw();put(f.shadow,10548,0);
            f.pixels(f.resolve(6));f.stream.push(c::Op::mapping,0,2,{});f.pixels(f.resolve(23,0x14));f.finish();
        }
        dumped(base/"replay");CHECK(replay_live(base/"tap/stream.livetap",base/"replayed")==1);
        size_t files=0,sources=0;
        for(const auto& entry:std::filesystem::directory_iterator(base/"direct")){CHECK(read(entry.path())==read(base/"replay"/entry.path().filename()));++files;sources+=entry.path().filename().string().find("-source-")!=std::string::npos;}
        CHECK(files>=4 && sources>=2);
    }
    for(uint32_t mode:{0u,3u,1u}) {
        // A tap also keeps CORE_TRANSPARENCY_AA: the scene resolved below depends on it.
        const auto base=root/("dump-a2c-"+std::to_string(mode));dumped(base/"direct");
        {
            Fixture f(4,~0u,{},1280,(base/"tap").string()+",1",mode);
            if(mode==3)put(f.shadow,0x2938,0x10106);
            f.bind(0x9000,surface(0,side,side,0,0));f.clear(1,0x80FFFFFF);const auto texture=f.resolve(6);
            clear_native(f);put(f.shadow,10556,0x0C);f.full();f.draw(1,&texture);put(f.shadow,10556,0);
            CHECK(f.pixels(f.resolve(6))[(30*side+30)*4+1]==(mode?std::byte{128}:std::byte{255}));f.finish();
        }
        const auto tap=read(base/"tap/stream.livetap");uint32_t flags;std::memcpy(&flags,tap.data()+8+8*4,4);CHECK(((flags>>28)&3)==mode);
        dumped(base/"replay");CHECK(replay_live(base/"tap/stream.livetap",base/"replayed")==1);
        for(const auto& entry:std::filesystem::directory_iterator(base/"direct"))CHECK(read(entry.path())==read(base/"replay"/entry.path().filename()));
        auto bad=tap;flags|=1u<<30;std::memcpy(bad.data()+8+8*4,&flags,4);
        const auto invalid=base/"invalid.livetap";{std::ofstream file(invalid,std::ios::binary);file.write(bad.data(),bad.size());}
        bool rejected=false;try{replay_live(invalid,base/"invalid");}catch(const std::runtime_error&){rejected=true;}CHECK(rejected);
    }
    _putenv_s("CORE_LIVE_DUMP_RESOLVES","");_putenv_s("CORE_FRAME_DUMP","");
    // The replayed image differs between the levels only through the coverage the tap asked for.
    const auto replayed=[&](uint32_t level){for(const auto& entry:std::filesystem::directory_iterator(root/("dump-"+std::to_string(level))/"replayed"))if(entry.path().extension()==".png")return read(entry.path());return std::vector<char>{};};
    CHECK(!replayed(0).empty() && replayed(0)!=replayed(4));
}
// The helper passes go through the pipeline library like the rest: a second run loads what the first stored.
void pipeline_library(const std::filesystem::path& root) {
    _putenv_s("CORE_PSO_LIBRARY",(root/"library").string().c_str());
    std::array<std::vector<std::byte>,2> results;
    for(auto& out:results) {
        Fixture f(4);f.native(0);f.clear(1,0xFF003000);f.native();f.clear(0x30,0);put(f.shadow,10548,depth_always);f.slanted();f.draw();put(f.shadow,10548,0);
        f.pixels(f.resolve(6));f.stream.push(c::Op::mapping,0,2,{});out=f.pixels(f.resolve(23,0x14));f.finish();
        CHECK(value(out,(30*side+40)*4)==far_z); // The comparison includes depth outside the slanted quad.
    }
    CHECK(results[0]==results[1] && std::filesystem::exists(sfr::shaders::shadow_gate_cache_path(root/"library")));
    _putenv_s("CORE_PSO_LIBRARY","off");
}
// A texture of one alpha through the alpha test: what lands in the multisampled native colour, in green.
uint32_t covered_green(uint32_t level,uint32_t transparency,uint32_t alpha_control,uint32_t alpha) {
    Fixture f(level,~0u,{},1280,{},transparency);
    f.bind(0x9000,surface(0,side,side,0,0));f.clear(1,(alpha<<24)|0xFFFFFF);const auto texture=f.resolve(6);
    f.native();f.clear(0x31,0xFF000000);put(f.shadow,10556,alpha_control);f.full();f.draw(1,&texture);put(f.shadow,10556,0);
    f.finish();return green_at(f.device->readback(false),30,30);
}
void transparency_key_rewriting() {
    bool rejected=false;
    try{(void)pso_key_for_level(PipelineKey{},4,2);}
    catch(const std::exception& e){rejected=std::string_view(e.what()).find("2 was removed")!=std::string_view::npos;}
    CHECK(rejected);
    for(uint32_t level:{2u,4u,8u})for(uint32_t samples:{1u,2u,4u,8u})for(uint32_t ps:{9u,13u})for(uint32_t format:{0u,87u})
    for(uint32_t blend:{0x10001u,0x10706u,0x10000u,0x1010001u,0x10101u,0x10106u})for(uint32_t enabled:{0u,16u})for(uint32_t native_a2c:{0u,1u}) {
        PipelineKey k{};k.vs=1;k.ps=2;k.vs_options=9;k.ps_options=ps;k.topology=3;k.formats[0]=format;k.write_mask[0]=15;k.samples=samples;
        k.blend[0]=blend;k.blend_flags=enabled|native_a2c;k.sanitize();
        PsoManifest m;m.generation=7;m.add(k,pso_phase_mask(3));m.add(CopyKey{87,0},pso_boot);
        for(uint32_t mode:{0u,3u,1u}) {
            auto expected=k;
            if(samples>1) {
                expected.samples=level;
                if(ps==13 && format) {
                    const bool blended=(k.blend_flags&16)!=0;
                    const bool additive=blended && ((k.blend[0]>>8)&31)==1;
                    const bool coverage=mode==1 || (mode==3 && !additive);
                    CHECK(rt0_additive(k)==additive);
                    expected.blend_flags=coverage?expected.blend_flags|1:expected.blend_flags&~1u;
                    CHECK(transparency_aa_coverage(k,mode)==coverage);
                }
            }
            const auto converted=pso_key_for_level(k,level,mode);CHECK(converted && std::memcmp(&*converted,&expected,sizeof(expected))==0);
            const auto prepared=pso_manifest_for_level(m,level,mode);
            CHECK(prepared.keys.size()==1 && prepared.keys.contains(expected) && prepared.phases(expected)==pso_phase_mask(3));
            CHECK(prepared.generation==7 && prepared.copies==m.copies && prepared.copy_phases==m.copy_phases);
            const auto off=pso_key_for_level(k,1,mode);CHECK(samples==1?(off && *off==k):!off);
        }
    }
}
void transparency_aa(const std::filesystem::path& root) {
    constexpr uint32_t alpha_test=0x0C,half=0x80,opaque=0xFF; // RB_COLORCONTROL: test on, passes above alpha ref 0.
    for(uint32_t level:{2u,4u,8u})for(uint32_t mode:{0u,3u,1u}) {
        const auto v=covered_green(level,mode,alpha_test,half);std::cout<<"level "<<level<<" transparency "<<mode<<" half alpha green "<<v<<std::endl;
        CHECK(mode?(v>0 && v<255):v==255);                    // Off keeps every sample; clear/full follow alpha without rewriting it.
        CHECK(covered_green(level,mode,alpha_test,opaque)==255); // Opaque texels keep every sample.
        CHECK(covered_green(level,mode,0,half)==255);            // No alpha test: no coverage from alpha.
    }
    for(uint32_t mode:{3u,1u})CHECK(covered_green(0,mode,alpha_test,half)==255); // No MSAA: logged once and ignored.
    // In the key only when on, multisampled and alpha tested.
    const auto keys_of=[&](uint32_t level,uint32_t transparency,uint32_t blend=0x10001) {
        const auto record=root/"a2c.record";std::filesystem::remove(record);_putenv_s("CORE_LIVE_PSO_RECORD",record.string().c_str());
        {
            Fixture f(level,~0u,{},1280,{},transparency);
            put(f.shadow,0x2938,blend);
            f.bind(0x9000,surface(0,side,side,0,0));f.clear(1,0x80FFFFFF);const auto texture=f.resolve(6);
            put(f.shadow,10556,alpha_test);f.bind(0x9000,surface(0,side,side,200,1));f.clear(1,0xFF000000);f.full();f.draw(1,&texture); // The chain's own surface: one sample.
            f.native();f.clear(0x31,0xFF000000);f.full();f.draw(1,&texture);
            put(f.shadow,10556,0);f.full();f.draw(1,&texture);f.finish();
        }
        _putenv_s("CORE_LIVE_PSO_RECORD","");return recorded(record);
    };
    for(const auto& k:keys_of(4,0))CHECK(!(k.blend_flags&1));
    for(uint32_t mode:{3u,1u}) {
        for(const auto& k:keys_of(0,mode))CHECK(!(k.blend_flags&1));
        size_t on=0;
        for(const auto& k:keys_of(4,mode)) {
            CHECK(bool(k.blend_flags&1)==(k.samples==4 && k.ps_options==13));on+=k.blend_flags&1;
            CHECK(k.samples==1 || k.samples==4);
        }
        CHECK(on==1);
    }
    for(uint32_t blend:{0x10001u,0x10706u,0x10000u,0x1010001u,0x10101u,0x10106u}) {
        const auto baseline=keys_of(4,0,blend);
        for(const auto& k:baseline)CHECK(k.blend[0]==(blend==0x10001u?0:blend));
        PsoManifest m;for(const auto& k:baseline)m.add(k,pso_phase_mask(3));
        for(uint32_t mode:{0u,3u,1u}) {
            const auto draws=keys_of(4,mode,blend);const auto prepared=pso_manifest_for_level(m,4,mode);
            CHECK(draws.size()==prepared.keys.size());
            for(const auto& k:draws)CHECK(prepared.keys.contains(k) && prepared.phases(k)==pso_phase_mask(3));
        }
    }
    // The boot rewrite gets there from a catalog recorded with the switch off, and back.
    PipelineKey k{};k.vs=1;k.ps=2;k.vs_options=9;k.ps_options=13;k.topology=3;k.formats[0]=87;k.write_mask[0]=15;k.samples=2;k.sanitize();
    for(uint32_t mode:{3u,1u}) {
        CHECK(pso_key_for_level(k,4,mode)->blend_flags&1);CHECK(!(pso_key_for_level(*pso_key_for_level(k,4,mode),2,0)->blend_flags&1));
        auto plain=k;plain.ps_options=9;CHECK(!(pso_key_for_level(plain,4,mode)->blend_flags&1));
        auto one=k;one.samples=1;CHECK(!(pso_key_for_level(one,4,mode)->blend_flags&1));
        auto depth_only=k;depth_only.formats[0]=0;depth_only.write_mask[0]=0;CHECK(!(pso_key_for_level(depth_only,4,mode)->blend_flags&1));
    }
    const auto catalog=root/"a2c.manifest",gaps=root/"a2c.gaps",local=root/"a2c.local";
    const auto pass=[&](Fixture& f) {
        f.bind(0x9000,surface(0,side,side,0,0));f.clear(1,0x80FFFFFF);const auto texture=f.resolve(6);
        f.native();f.clear(0x31,0xFF000000);put(f.shadow,10556,alpha_test);f.full();f.draw(1,&texture);put(f.shadow,10556,0);
    };
    _putenv_s("CORE_LIVE_PSO_RECORD",(root/"a2c.catalog").string().c_str());{Fixture f(2);pass(f);f.finish();}_putenv_s("CORE_LIVE_PSO_RECORD","");
    write_pso_file(catalog,encode_manifest(read_manifest(root/"a2c.catalog")));
    _putenv_s("CORE_PSO_MANIFEST_SHIPPED",catalog.string().c_str());_putenv_s("CORE_PSO_GAP_FILE",gaps.string().c_str());_putenv_s("CORE_PSO_MANIFEST",local.string().c_str());
    for(uint32_t mode:{3u,1u}) {Fixture f(4,~0u,{},1280,{},mode);f.device->prepare();pass(f);const auto t=f.finish();CHECK(t.draws_submitted==1 && !t.pso_misses);}
    CHECK(read_manifest(gaps).keys.empty());
    _putenv_s("CORE_PSO_MANIFEST_SHIPPED","off");_putenv_s("CORE_PSO_GAP_FILE",(root/"gaps.txt").string().c_str());_putenv_s("CORE_PSO_MANIFEST",(root/"manifest").string().c_str());
}
void frame_interpolation(const std::filesystem::path& root) {
    // Blended images re-execute the recorded list: the MSAA resolve must be inside it, in the states it expects.
    _putenv_s("CORE_LIVE_PSO1","none");_putenv_s("CORE_LIVE_L4B","none");_putenv_s("CORE_LIVE_HOLD_PARTIAL","off");
    {
        Fixture f(4,~0u,2);size_t blends=0;
        const auto edge_of=[&](const Image& image) {
            std::set<uint32_t> edge;
            for(uint32_t y=0;y<side;++y)for(uint32_t x=0;x<side;++x)if(const auto v=green_at(image,x,y);v!=0 && v!=255)edge.insert(v);
            CHECK(edge.size()==3 && green_at(image,4,4)==255 && green_at(image,40,4)==0);
        };
        for(unsigned i=0;i<12;++i) {
            f.device->frame_racing(true,false);f.native();f.clear(0x31,0xFF000000);put(f.shadow,10548,depth_always);f.slanted();f.draw();put(f.shadow,10548,0);
            f.device->end_frame(++f.frame,0,0,true);f.device->drain();f.device->poll();
            edge_of(f.device->readback(false));
            for(const auto& [id,image]:f.device->take_dumps(true)){edge_of(image);blends+=(id&interp_dump_bit)!=0;}
        }
        CHECK(blends>=5); // Dumped native images of re-executed lists, not only of real frames.
    }
    _putenv_s("CORE_LIVE_PSO1","");_putenv_s("CORE_LIVE_L4B","");_putenv_s("CORE_LIVE_HOLD_PARTIAL","");
}
// Runtime switches, no window: a request takes effect at the frame boundary and draws what a device started at that value draws.
void gfx_switching() {
    constexpr auto msaa=GfxOption::msaa;
    const auto scene=[](Fixture& f,bool native) {
        if(native)f.native();else {f.bind(0x9000,surface(0,side,side,0,1));f.bind(0x9200,surface(1,side,side,100,1,true),true);}
        f.clear(0x31,0xFF000000);put(f.shadow,10548,depth_always);f.write_mask=2;f.slanted();f.draw();put(f.shadow,10548,0);
        auto out=f.pixels(f.resolve(6));f.stream.push(c::Op::mapping,0,2,{});f.finish();return out;
    };
    for(bool native:{true,false}) {
        std::map<uint32_t,std::vector<std::byte>> alone;
        for(uint32_t level:{0u,2u,4u,8u}){Fixture f(level);alone[level]=scene(f,native);}
        CHECK(alone[0]!=alone[4] && alone[2]!=alone[8]);
        auto f=std::make_unique<Fixture>(0);CHECK(scene(*f,native)==alone[0]);
        const uint32_t order[]={2,4,8,0,2,8,4,0};
        for(const auto level:order) {
            for(unsigned presses=0;;++presses) { // The levels only go round: the empty frames between are levels passed on the way.
                CHECK(presses<4);
                f->device->gfx_press(msaa);
                f->native(0);f->stream.send(*f->device);f->finish();
                if(f->device->options().msaa_used==level)break;
            }
            CHECK(f->device->options().msaa==level);
            CHECK(scene(*f,native)==alone[level]);
        }
    }
    // Only what the adapter offers, and a level changes only between frames.
    {
        auto f=std::make_unique<Fixture>(0,2|8);std::vector<uint32_t> levels;
        for(unsigned i=0;i<3;++i){f->device->gfx_press(msaa);CHECK(f->device->options().msaa_used==(levels.empty()?0:levels.back()));scene(*f,true);levels.push_back(f->device->options().msaa_used);}
        CHECK((levels==std::vector<uint32_t>{2,8,0}));
    }
    // Transparency AA: nothing with one sample, then what a device started with it draws, and back.
    {
        constexpr uint32_t alpha_test=0x0C,half=0x80;
        const auto expected=covered_green(4,3,alpha_test,half); // Devices one at a time: each opens the shader cache alone.
        auto f=std::make_unique<Fixture>(4);
        const auto green=[&]{
            f->bind(0x9000,surface(0,side,side,0,0));f->clear(1,(half<<24)|0xFFFFFF);const auto texture=f->resolve(6);
            f->native();f->clear(0x31,0xFF000000);put(f->shadow,10556,alpha_test);f->full();f->draw(1,&texture);put(f->shadow,10556,0);
            f->finish();return green_at(f->device->readback(false),30,30);
        };
        const auto off=green();CHECK(off==255);
        f->device->gfx_press(GfxOption::transparency_aa);
        const auto on=green();CHECK(on==expected && on<255 && f->device->options().transparency_aa==3);
        f->device->gfx_press(GfxOption::transparency_aa);CHECK(green()==on && f->device->options().transparency_aa==1);
        f->device->gfx_press(GfxOption::transparency_aa);CHECK(green()==off && f->device->options().transparency_aa==0);
        put(f->shadow,0x2938,0x10706);const auto blended_off=green();
        f->device->gfx_press(GfxOption::transparency_aa);CHECK(green()<blended_off && f->device->options().transparency_aa==3);
        f->device->gfx_press(GfxOption::transparency_aa);CHECK(green()<blended_off && f->device->options().transparency_aa==1);
        f->device->gfx_press(GfxOption::transparency_aa);CHECK(green()==blended_off && f->device->options().transparency_aa==0);
        put(f->shadow,0x2938,0x10106);const auto additive_off=green();
        f->device->gfx_press(GfxOption::transparency_aa);CHECK(green()==additive_off && f->device->options().transparency_aa==3);
        f->device->gfx_press(GfxOption::transparency_aa);CHECK(green()<additive_off && f->device->options().transparency_aa==1);
        f->device->gfx_press(GfxOption::transparency_aa);CHECK(green()==additive_off && f->device->options().transparency_aa==0);
        f.reset();auto one=std::make_unique<Fixture>(0);one->device->gfx_press(GfxOption::transparency_aa);
        one->bind(0x9000,surface(0,side,side,0,0));one->clear(1,(half<<24)|0xFFFFFF);const auto texture=one->resolve(6);
        one->native();one->clear(0x31,0xFF000000);put(one->shadow,10556,alpha_test);one->full();one->draw(1,&texture);one->finish();
        CHECK(one->device->options().transparency_aa==3 && green_at(one->device->readback(false),30,30)==255);
    }
    // Shadow: the surface and its resolve follow each scale, with nothing left at the old one, and come back the same.
    {
        constexpr uint32_t size=768;
        const auto shadow_scene=[&](Fixture& f){
            put(f.shadow,12832,std::bit_cast<uint32_t>(float(size)));put(f.shadow,12836,std::bit_cast<uint32_t>(float(size)));
            f.bind(0x9000,surface(0,size,size,0,0));f.clear(1,0xFF000000);f.write_mask=2;const float edge=2*(384-.5f)/size-1;f.quad({-2,-2,near_z,edge,-2,near_z,-2,2,near_z,edge,2,near_z});f.draw();
            auto out=f.pixels(f.resolve(6,0,size,size));f.stream.push(c::Op::mapping,0,2,{});const auto t=f.finish();CHECK(t.draws_submitted==1 && !t.targets.unknown_resolve_recipes);return out;
        };
        auto f=std::make_unique<Fixture>(0);const auto first=shadow_scene(*f);
        CHECK(first[(100*size+100)*4+1]==std::byte{255} && first[(100*size+600)*4+1]==std::byte{});
        for(const uint32_t scale:{1u,2u,4u,0u}) {
            f->device->gfx_press(GfxOption::shadow_scale);
            const auto image=shadow_scene(*f);CHECK(f->device->options().shadow_scale==scale);
            CHECK(image==first); // A straight edge on a pixel boundary reads the same at every scale.
        }
    }
    // Render Size: every 25% step of the output height rebuilds the native targets at its scale, and Original draws
    // what it drew before (no surface or resolve left at another scale).
    {
        const auto base=[&]{Fixture f0(0);return scene(f0,true);}();
        auto f=std::make_unique<Fixture>(0);CHECK(scene(*f,true)==base);
        for(const uint32_t percent:{25u,50u,75u,100u,125u,150u,175u,200u,225u,250u,275u,300u,0u}) {
            f->device->gfx_press(GfxOption::resolution);
            const auto image=scene(*f,true);
            CHECK(f->device->options().resolution_scale==percent);
            CHECK(f->device->options().scale_y==output_scale(36,percent,720) && f->device->options().scale_x==output_scale(36,percent,720).fitted(1280));
            if(!percent)CHECK(image==base);
        }
    }
    // Anisotropy reaches a guest texture's next bind and leaves a resolved one alone.
    {
        auto f=std::make_unique<Fixture>(0);FetchWords linear=fetch(6);linear[3]|=(1u<<19)|(1u<<21);
        const auto writes=[&]{
            f->native();f->clear(0x31,0xFF000000);f->full();f->draw(1,&linear);return f->finish().targets.sampler_writes;
        };
        CHECK(writes()==1);CHECK(writes()==0);
        for(const uint32_t level:{2u,4u,8u,16u}){f->device->gfx_press(GfxOption::anisotropy);CHECK(writes()==1);CHECK(f->device->options().anisotropy==level);}
        f->device->gfx_press(GfxOption::anisotropy);CHECK(writes()==0); // Back at 0: the first sampler, already made.
    }
    // Creating runtime switch state leaves both the output and frame dump free of settings text.
    {
        auto f=std::make_unique<Fixture>(0);f->device->gfx_press(GfxOption::anisotropy);put(f->shadow,12832,std::bit_cast<uint32_t>(1280.0f));put(f->shadow,12836,std::bit_cast<uint32_t>(720.0f));
        f->native(0);f->clear(1,0xFFFFFFFF);f->device->end_frame(++f->frame,0,0,true);f->device->drain();f->device->poll();
        const auto dumps=f->device->take_dumps(false);CHECK(dumps.size()==1 && green_at(dumps[0].second,9,9)==255);
        CHECK(green_at(f->device->readback(true),9,9)==255);
    }
    // Interpolation: a list recorded at the old setting must not run again after its targets went.
    _putenv_s("CORE_LIVE_PSO1","none");_putenv_s("CORE_LIVE_L4B","none");_putenv_s("CORE_LIVE_HOLD_PARTIAL","off");
    {
        auto f=std::make_unique<Fixture>(0,~0u,2);
        for(unsigned i=0;i<24;++i) {
            if(i%4==3)f->device->gfx_press(msaa);
            if(i%6==5)f->device->gfx_press(GfxOption::shadow_scale);
            f->device->frame_racing(true,false);f->native();f->clear(0x31,0xFF000000);put(f->shadow,10548,depth_always);f->slanted();f->draw();put(f->shadow,10548,0);
            f->device->end_frame(++f->frame);f->device->drain();f->device->poll();
            const auto image=f->device->readback(false);
            CHECK(green_at(image,4,4)==255 && green_at(image,40,4)==0);
        }
    }
    _putenv_s("CORE_LIVE_PSO1","");_putenv_s("CORE_LIVE_L4B","");_putenv_s("CORE_LIVE_HOLD_PARTIAL","");
}
int main(int argc,char** argv) try {
    transparency_key_rewriting();
    const bool keys_only=argc==2 && std::string_view(argv[1])=="--keys-only";
    CHECK(keys_only || (argc==2 && std::string_view(argv[1])=="--warp"));
    const auto root=std::filesystem::temp_directory_path()/("live-msaa-"+std::to_string(GetCurrentProcessId()));
    CHECK(std::filesystem::create_directory(root));
    struct Cleanup {std::filesystem::path path;~Cleanup(){std::error_code error;std::filesystem::remove_all(path,error);}} cleanup{root};
    {
        Options options;options.transparency_aa=2;
        {StreamTap tap(root.string()+",1",options);tap.finish(1);}
        bool rejected=false;
        try{replay_live(root/"stream.livetap",root/"removed-taa",true);}
        catch(const std::exception& e){rejected=std::string_view(e.what()).find("2 (NOBLEND) was removed")!=std::string_view::npos;}
        CHECK(rejected);
    }
    if(keys_only)return 0;
    for(const auto [name,setting]:{std::pair{"CORE_PSO_MANIFEST",(root/"manifest").string()},std::pair{"CORE_SHADER_CACHE",(root/"shaders.cache").string()},
        std::pair{"CORE_PSO_GAP_FILE",(root/"gaps.txt").string()},std::pair{"CORE_PSO_LIBRARY",std::string("off")},std::pair{"CORE_PSO_MANIFEST_SHIPPED",std::string("off")}})
        _putenv_s(name,setting.c_str());
    step_down();std::cout<<"step_down ok"<<std::endl;
    key_rewriting(root);std::cout<<"key_rewriting ok"<<std::endl;
    default_level_ignores_guest_samples(root);only_guest_multisampled_passes(root);std::cout<<"target selection ok"<<std::endl;
    for(uint32_t level:{0u,2u,4u,8u})for(bool native:{true,false}){pass_at_each_level(level,native);std::cout<<"level "<<level<<(native?" native":" edram")<<" ok"<<std::endl;}
    for(uint32_t level:{0u,2u,4u,8u}){clears_reach_readers(level,true);clears_reach_readers(level,false);frame_end_reaches_screen(level);}std::cout<<"clears and screen ok"<<std::endl;
    colour_clear_survives_promotion();std::cout<<"promotion ok"<<std::endl;
    const auto baseline=aliased_bytes(0);for(uint32_t level:{2u,4u,8u})CHECK(aliased_bytes(level)==baseline);std::cout<<"aliases ok"<<std::endl;
    for(uint32_t level:{2u,4u,8u}){native_word_switches(level);front_buffer_resolve(level);}std::cout<<"native paths ok"<<std::endl;
    const auto wide=wide_resolves(0);for(uint32_t level:{2u,4u,8u})CHECK(wide_resolves(level)==wide);std::cout<<"wide resolves ok"<<std::endl;
    dumps_and_taps(root);std::cout<<"dumps and taps ok"<<std::endl;
    pipeline_library(root);std::cout<<"library ok"<<std::endl;
    transparency_aa(root);std::cout<<"transparency ok"<<std::endl;
    frame_interpolation(root);std::cout<<"interpolation ok"<<std::endl;
    gfx_switching();std::cout<<"gfx switching ok"<<std::endl;
    return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
