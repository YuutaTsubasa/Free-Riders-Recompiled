// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/device.h"
#include "live/state.h"
#include "shaders/container.h"
#include "shaders/dxc.h"
#include "live_shader_fixture.h"
#include "live_l4_fixture.h"
#include <array>
#include <cstdlib>
#include <iostream>

using namespace core::live;
using namespace sfr::shaders;
namespace c=core::capture;
#define CHECK(x) require(bool(x),#x)
template<class F> void rejects(F f) {bool rejected=false;try{f();}catch(const std::exception&){rejected=true;}CHECK(rejected);}
struct FixtureFiles {
    std::filesystem::path root=std::filesystem::temp_directory_path()/("live-l1-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    FixtureFiles() {
        CHECK(std::filesystem::create_directory(root));
        _putenv_s("CORE_PSO_MANIFEST",(root/"live.manifest").string().c_str());
    }
    ~FixtureFiles() {
        _putenv_s("CORE_SHADER_CACHE","");_putenv_s("CORE_PSO_MANIFEST","");
        std::error_code error;std::filesystem::remove_all(root,error);
    }
    void cache(const char* name) {_putenv_s("CORE_SHADER_CACHE",(root/name).string().c_str());}
};
using live_fixture::fixture;
using live_fixture::Stream;
void helpers() {
    CHECK(debug_flags("")==0);
    CHECK(debug_flags("white_ps,no_depth,no_blend,no_alpha_test")==15);
    CHECK(debug_flags("stages,draw_color")==uint32_t(stages|draw_color));
    CHECK(!(debug_flags("white_ps,draw_color,no_depth")&stages));
    CHECK(debug_flags("no_depth,no_depth")==no_depth);
    rejects([]{debug_flags("white_ps,");});rejects([]{debug_flags("no_depthx");});rejects([]{debug_flags(",no_depth");});
    CHECK(shader_booleans(0xFFFF0009,false)==9);
    CHECK(shader_booleans(0xFFFF0009,true)==0x00090000);
    CHECK(alpha_function(0x8700000C)==4);
    CHECK(alpha_function(0x8700000C,no_alpha_test)==7);
    CHECK(alpha_function(4)==7);
    std::promise<int> pending;auto future=pending.get_future().share();
    CHECK(!ready(future));pending.set_value(1);CHECK(ready(future) && future.get()==1);
    CHECK(!ready(std::shared_future<int>{}));
    std::promise<int> failed;auto failure=failed.get_future().share();
    failed.set_exception(std::make_exception_ptr(std::runtime_error("compile failed")));
    CHECK(ready(failure));rejects([&]{failure.get();});
    CHECK((unpack_loop(0x007F80FF)==std::array<int32_t,4>({-1,-128,127,0})));
    CHECK((depth_bias(0,3,{16,0.0000001f,32,0.5f},2)==std::pair<int32_t,float>(0,0)));
    CHECK((depth_bias(0x800,3,{16,0.0000001f,32,0.5f},2)==std::pair<int32_t,float>(8,2)));
    CHECK((depth_bias(0x800,3,{16,0.0000001f,32,0.5f},1.5f)==std::pair<int32_t,float>(8,1.5f)));
    CHECK((depth_bias(0x1001,3,{16,0,32,-0.0000001f},2)==std::pair<int32_t,float>(-8,4)));
    PipelineKey a{},b{};a.depth=0xFFFFFFFF;a.stencil_masks=0xFFFF00;a.bias.fill(0x3F800000);b=a;b.depth=0;b.stencil_masks=0;b.bias={};
    a.sanitize();b.sanitize();CHECK(a==b);
    a.formats[0]=b.formats[0]=87;a.write_mask[0]=b.write_mask[0]=15;a.blend[0]=0x10001;b.blend[0]=0;a.sanitize();b.sanitize();CHECK(a==b);
    a.blend_flags=16;a.sanitize();CHECK(!(a==b)); // ZERO + ZERO still enables blending.
    a.blend_flags=0;
    a.depth_format=b.depth_format=20;a.depth=b.depth=2;a.bias[0]=0x3F800000;a.sanitize();b.sanitize();CHECK(!(a==b));
    PipelineKey debug_key=a;debug_key.depth=0xFFFFFFFF;debug_key.blend_flags=17;debug_key.blend.fill(0x06070607);
    debug_key.debug_override(no_depth|no_blend);debug_key.sanitize();
    CHECK((debug_key.depth==0 && debug_key.bias==std::array<uint32_t,4>{} && debug_key.blend_flags==0));
    CHECK(debug_key.formats[0]==a.formats[0] && debug_key.write_mask[0]==a.write_mask[0]);
    ArenaRetirement arena;arena.reference(100,20,1);arena.reference(200,20,2);arena.reference(110,20,3);
    CHECK(arena.conflict(115,1)==3);arena.retire(1);CHECK(arena.conflict(100,5)==0);CHECK(arena.conflict(210,1)==2);
    arena.retire(2);CHECK(arena.conflict(210,1)==0);CHECK(arena.conflict(125,1)==3);arena.retire(3);CHECK(arena.ranges.empty());
    std::array<std::byte,4> endian{std::byte{0x12},std::byte{0x34},std::byte{0x56},std::byte{0x78}};
    CHECK(be_word(endian,0)==0x12345678);swap_endian(endian,2);CHECK(endian[0]==std::byte{0x34});swap_endian(endian,2);swap_endian(endian,4);CHECK(endian[0]==std::byte{0x78});
    rejects([&]{swap_endian(std::span(endian).first(3),2);});rejects([&]{be_word(endian,1);});
    const std::array<uint32_t,4> order{4,7,9,11};
    CHECK(convert_topology(5,order)==std::vector<uint32_t>({4,7,9,4,9,11}));
    CHECK(convert_topology(13,order)==std::vector<uint32_t>({4,7,9,4,9,11}));
    float low=1,high=0;CHECK(flip_viewport(low,high,false));CHECK(low==0 && high==1);CHECK(1.0f-0.25f==0.75f);
    low=1;high=0;CHECK(!flip_viewport(low,high,true));CHECK(low==1 && high==0);
    auto code=translate_hlsl(fixture(true),{9});CHECK(code.source.find("output.oPos.w - output.oPos.z")!=std::string::npos);
    CHECK(code.source.find("output.oPos.w = 1.0")==std::string::npos);
    CHECK(code.source.find("sfrScreenOffset * output.oPos.w")!=std::string::npos);
    CHECK(code.source.find("sfrVte & 1024u")<code.source.find("sfrVte & 256u"));
    CHECK(code.source.find("sfrVte & 512u")<code.source.find("sfrScreenScale != 0.0"));
    CHECK(code.source.find("sfrScreenScale != 0.0")<code.source.find("output.oPos.xy += g_HalfPixelOffset"));
    CHECK(code.source.find("output.oPos.xy += g_HalfPixelOffset")<code.source.find("output.oPos.w - output.oPos.z"));
    CHECK(translate_hlsl(fixture(true),{1}).source.find("sfrFlipZ")==std::string::npos);
    code=translate_hlsl(fixture(false),{13});
    CHECK(code.source.find("sfrAlphaFunction : packoffset(c20.x)")!=std::string::npos);
    CHECK(code.source.find("output.oC0.w > g_AlphaThreshold")!=std::string::npos);
    CHECK(translate_hlsl(fixture(false),{5}).source.find("sfrAlphaFunction")==std::string::npos);
    // Check the emitter's bool bit against the upload helper; PS b3 is shared bit 19.
    auto boolean=fixture(false);store_be32(boolean,144,2);store_be32(boolean,184,84);store_be32(boolean,188,3);
    store_be32(boolean,192,1u<<16);store_be32(boolean,196,120);boolean[216]='b';
    CHECK(translate_hlsl(boolean,{13}).source.find("#define b (1 << 19)")!=std::string::npos);
    CHECK(shader_booleans(1u<<3,true)==1u<<19);
}
void shader_validation() {
    ShaderLibrary library({},1,ShaderFormats::dxil);
    for(auto [vertex,options]:{std::pair{true,1u},{true,9u},{false,9u},{false,13u}}) {
        auto raw=fixture(vertex);auto shader=library.get(make_key(raw,{options}),raw);
        validate_dxil(shader->dxil);
        CHECK(shader->spirv.empty() && shader->spirv_ms==0);
        auto truncated=shader->dxil;truncated.resize(32);
        rejects([&]{validate_dxil(truncated);});
    }
}
void triangle() {
    FixtureFiles files;files.cache("triangle.cache");
    _putenv_s("CORE_LIVE_DEBUG","stages");
    _putenv_s("CORE_FRAME_DUMP","fixture,1");
    Options options;options.warp=true;options.window=false;options.vsync=false;options.width=128;options.height=72;
    Device device(options);Clear clear;clear.flags=0x10;clear.depth=0;clear.clip={0,0,1280,720};device.clear(clear);Stream stream;stream.shader(0x1000,true);stream.shader(0x2000,false);
    std::array<std::byte,0x5E8C> shadow{};
    auto put=[&](uint32_t at,uint32_t value){const auto be=__builtin_bswap32(value);std::memcpy(shadow.data()+at,&be,4);};
    put(12872,0x1000);put(12868,0x2000);put(12616,0x71700000);put(12632,0x71701000);put(12036,15);put(0x2938,0x10001);put(10572,0x43F);put(10548,0x46);
    put(12832,std::bit_cast<uint32_t>(1280.0f));put(12836,std::bit_cast<uint32_t>(720.0f));put(12840,std::bit_cast<uint32_t>(1.0f));
    put(1152+95*8,0x10003);put(1156+95*8,36|2);
    for(unsigned i=0;i<4;++i)put(6016+i*4,std::bit_cast<uint32_t>(0.5f));
    stream.push(c::Op::device,0,0x71600000,shadow);
    const std::array<float,9> triangle{-.75f,-.75f,.25f,.75f,-.75f,.25f,0,.75f,.25f};
    auto raw=std::as_bytes(std::span(triangle));std::vector<std::byte> be(raw.begin(),raw.end());swap_endian(be,4);
    stream.push(c::Op::bytes,0x10000,5,be);
    stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});stream.send(device);
    device.end_frame(1);device.drain();auto timing=device.poll();
    CHECK(timing.size()==1 && timing[0].draws_submitted==1 && timing[0].draws_skipped_not_ready==0 && timing[0].shader_misses==0);
    // The cold draw already wrote depth; repeating it would fail strict GREATER on equality.
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);uint64_t frame=1;
    CHECK(timing[0].pso_count==1);
    CHECK(timing[0].draws_skipped_not_ready==0);
    CHECK(timing[0].stages.native==1 && timing[0].stages.color_write==1 && timing[0].stages.vs_pass==1);
    CHECK(timing[0].stages.clip_pass==1 && timing[0].stages.raster_pass==1 && timing[0].stages.samples_pass==1);
    CHECK(timing[0].stages.gpu_unmeasured==0);
    auto image=fixture_readback(device,false);const auto center=(size_t(image.height/2)*image.width+image.width/2)*4;
    CHECK(image.bgra[center]>240 && image.bgra[center+1]>240 && image.bgra[center+2]>240);
    for(unsigned steady=0;steady<8;++steady) {
        device.clear(clear);
        for(unsigned i=0;i<3;++i)stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});
        stream.send(device);device.end_frame(++frame);device.drain();timing=device.poll();
        CHECK(timing.size()==1 && timing[0].draws_submitted==3 && !timing[0].draws_skipped_not_ready);
        CHECK(timing[0].pso_count==1 && !timing[0].pso_misses && !timing[0].targets.readiness_waits);
        CHECK(timing[0].targets.table_binds==4 && !timing[0].targets.srv_writes && !timing[0].targets.sampler_writes);
    }
    // A farther red triangle must fail GREATER against the stored inverted depth.
    for(unsigned i=0;i<4;++i)put(6016+i*4,std::bit_cast<uint32_t>(i==0 || i==3?0.5f:0.0f));
    stream.push(c::Op::device,0,0x71600000,shadow);
    auto second=triangle;for(unsigned i=2;i<second.size();i+=3)second[i]=.9f;
    raw=std::as_bytes(std::span(second));be.assign(raw.begin(),raw.end());swap_endian(be,4);stream.push(c::Op::bytes,0x10000,5,be);
    stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});stream.send(device);
    device.end_frame(++frame);device.drain();timing=device.poll();CHECK(timing.size()==1 && timing[0].stages.samples_pass==0);
    image=fixture_readback(device,false);CHECK(image.bgra[center]>240 && image.bgra[center+1]>240);
    // All alpha functions share a PSO; strict GREATER must reject equality, unlike GEQUAL.
    put(10548,0);put(10500,std::bit_cast<uint32_t>(1.0f));
    for(unsigned i=0;i<4;++i)put(6016+i*4,std::bit_cast<uint32_t>(0.5f));
    clear.flags=1;clear.color=0xFF000000;
    const std::array<bool,8> passes{false,false,true,true,false,false,true,true};
    uint64_t alpha_psos=0;
    for(uint32_t function=0;function<8;++function) {
        put(10556,0x87000008|function);stream.push(c::Op::device,0,0x71600000,shadow);stream.send(device);
        do {
            CHECK(std::chrono::steady_clock::now()<deadline);Sleep(1);device.clear(clear);
            stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});stream.send(device);
            device.end_frame(++frame,0,0,true);device.drain();timing=device.poll();
            device.take_dumps();device.take_dumps(true);
            CHECK(timing.size()==1 && timing[0].shader_misses==0 && timing[0].stages.pso_failed==0);
        } while(!timing[0].draws_submitted);
        image=fixture_readback(device,false);
        CHECK((image.bgra[center]>240)==passes[function]);
        CHECK(timing[0].stages.samples_pass==uint64_t(passes[function]));
        if(!function)alpha_psos=timing[0].pso_count;
        else if(function<7)CHECK(timing[0].pso_count==alpha_psos);
    }
    // Nonunit W and a nonzero viewport origin must still put pixel-space output at guest coordinates.
    put(10548,0);put(10556,0);put(12824,std::bit_cast<uint32_t>(80.0f));put(12828,std::bit_cast<uint32_t>(40.0f));
    put(12832,std::bit_cast<uint32_t>(1120.0f));put(12836,std::bit_cast<uint32_t>(640.0f));
    const std::array<float,12> pixels{100,100,.25f,1180,100,.25f,100,620,.25f,1180,620,.25f};
    for(uint32_t vte:{0x400u,0x300u}) {
        put(10572,vte);put(1156+95*8,48|2);stream.push(c::Op::device,0,0x71600000,shadow);
        auto vertices=pixels;if(vte==0x300)for(auto& v:vertices)v*=.5f; // XY/Z divided by W, reciprocal W output.
        {auto bytes=std::as_bytes(std::span(vertices));be.assign(bytes.begin(),bytes.end());}swap_endian(be,4);
        stream.push(c::Op::bytes,0x10000,5,be);stream.send(device);device.clear(clear);
        stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,6,0,4,0,0,0,0,0});stream.send(device);
        device.end_frame(++frame);device.drain();timing=device.poll();
        CHECK(timing.size()==1 && timing[0].draws_submitted==1 && timing[0].stages.raster_pass==1 && timing[0].stages.samples_pass==1);
        image=fixture_readback(device,false);
        CHECK(image.bgra[(150*image.width+300)*4]>240);
        CHECK(image.bgra[(50*image.width+150)*4]==0);
    }
    put(10572,0x43F);put(12824,0);put(12828,0);put(12832,std::bit_cast<uint32_t>(1280.0f));put(12836,std::bit_cast<uint32_t>(720.0f));
    put(1156+95*8,36|2);raw=std::as_bytes(std::span(triangle));be.assign(raw.begin(),raw.end());swap_endian(be,4);
    _putenv_s("CORE_LIVE_DEBUG","white_ps,no_depth,no_blend,no_alpha_test");
    files.cache("white.cache");
    {
    Device debug_device(options);Stream debug_stream;debug_stream.shader(0x1000,true);debug_stream.shader(0x2000,false);
    put(10548,2);put(10556,8);put(0x2938,0); // NEVER depth/alpha and ZERO/ZERO blend would hide every pixel.
    debug_stream.push(c::Op::device,0,0x71600000,shadow);debug_stream.push(c::Op::bytes,0x10000,5,be);debug_stream.send(debug_device);
    const auto debug_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);uint64_t debug_frame=0;
    do {
        CHECK(std::chrono::steady_clock::now()<debug_deadline);Sleep(1);
        debug_stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});debug_stream.send(debug_device);
        debug_device.end_frame(++debug_frame);debug_device.drain();timing=debug_device.poll();CHECK(timing.size()==1);
        CHECK(timing[0].shader_misses==0 && timing[0].stages.pso_failed==0);
    } while(!timing[0].draws_submitted);
    image=fixture_readback(debug_device,false);CHECK(image.bgra[center]>240 && image.bgra[center+1]>240 && image.bgra[center+2]>240);
    CHECK(!timing[0].stages.depth_enabled && !timing[0].stages.blend_enabled && !timing[0].stages.alpha_enabled);
    CHECK(timing[0].stages.gpu_unmeasured==1 && !timing[0].stages.vs_pass && !timing[0].stages.samples_pass);
    }
    _putenv_s("CORE_LIVE_DEBUG","draw_color,white_ps,no_depth,no_blend,no_alpha_test");files.cache("color.cache");
    Device color_device(options);Stream color_stream;color_stream.shader(0x1000,true);color_stream.shader(0x2000,false);
    color_stream.push(c::Op::bytes,0x10000,5,be);color_stream.send(color_device);
    uint64_t color_frame=0;const auto color_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    do {
        CHECK(std::chrono::steady_clock::now()<color_deadline);Sleep(1);color_device.clear(clear);
        put(0x2F00,1);put(12852,0);put(12856,0);put(12860,640);put(12864,720);
        color_stream.push(c::Op::device,0,0x71600000,shadow);color_stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});
        put(12852,640);put(12860,1280);color_stream.push(c::Op::device,0,0x71600000,shadow);
        color_stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});color_stream.send(color_device);
        color_device.end_frame(++color_frame);color_device.drain();timing=color_device.poll();
        CHECK(timing.size()==1 && !timing[0].shader_misses && !timing[0].stages.pso_failed);
    } while(timing[0].draws_submitted!=2);
    image=fixture_readback(color_device,false);std::array<uint8_t,3> left{},right{};
    const auto left_at=(size_t(image.height/2)*image.width+image.width*2/5)*4,right_at=(size_t(image.height/2)*image.width+image.width*3/5)*4;
    for(unsigned i=0;i<3;++i) {
        left[i]=image.bgra[left_at+i];right[i]=image.bgra[right_at+i];
        CHECK(left[i]>=64 && left[i]<=191 && right[i]>=64 && right[i]<=191);
    }
    CHECK(left!=right && timing[0].stages.gpu_unmeasured==2 && !timing[0].stages.vs_pass);
    _putenv_s("CORE_LIVE_DEBUG","");_putenv_s("CORE_FRAME_DUMP","");
}
int main(int argc,char** argv) try {
    CHECK(argc==1 || (argc==2 && std::string_view(argv[1])=="--validate-dxil") || (argc==3 && std::string_view(argv[1])=="--warp"));
    FixtureCapture capture(argc==3?argv[2]:nullptr);shader_validation();helpers();if(argc!=2)triangle();return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
