// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/l4b.h"
#include "live/pso_library.h"
#include "live/pso_desc.h"
#include "live_shader_fixture.h"
#include "shaders/shadow_gate.h"
#include "shaders/ps_diagnostic.h"
#include <dxgi1_6.h>
#include <xxhash.h>
#include <iostream>
#include <random>

using namespace core::live;
using namespace sfr::shaders;
using live_fixture::fixture;
using live_fixture::Stream;
namespace c=core::capture;
#define CHECK(x) require(bool(x),#x)
template<class F> void rejects(F action) {bool failed=false;try{action();}catch(const std::exception&){failed=true;}CHECK(failed);}
void setting(const char* name,const std::string& value) {CHECK(_putenv_s(name,value.c_str())==0);}
PipelineKey triangle_key() {
    PipelineKey k;k.vs=make_key(fixture(true),{9}).hash;k.ps=make_key(fixture(false),{9}).hash;
    k.vs_options=k.ps_options=9;k.topology=3;k.formats[0]=87;k.write_mask[0]=15;k.sanitize();return k;
}
void cpu() {
    CHECK(l4b_flags("all")==63 && !l4b_flags("none"));CHECK(l4b_flags("library,policy,library")==17);
    for(auto value:{"","all,boot","near","boot,",",boot"})rejects([&]{l4b_flags(value);});
    setting("CORE_LIVE_L4B","all");setting("CORE_LIVE_PSO_WORKERS","100");setting("CORE_LIVE_PSO_WORKERS_PLAY","0");
    auto config=l4b_config();CHECK(config.workers==11 && config.play_workers==1 && config.skip);CHECK(!l4b_config(true).skip);
    setting("CORE_LIVE_PSO_POLICY","wait");CHECK(!l4b_config().skip);setting("CORE_LIVE_PSO_POLICY","invalid");rejects([]{l4b_config();});
    setting("CORE_LIVE_L4B","none");CHECK(!l4b_config().flags && !l4b_config().skip);
    for(auto name:{"CORE_LIVE_PSO_POLICY","CORE_LIVE_PSO_WORKERS","CORE_LIVE_PSO_WORKERS_PLAY"})setting(name,"");
    PsoBudget budget{2};budget.charge(.7);CHECK(budget.remaining_ms>1.29 && budget.remaining_ms<1.31);budget.charge(2);CHECK(budget.remaining_ms==0);
    PipelineKey k;k.topology=3;k.vs=12;k.ps=45;k.formats[0]=87;k.write_mask[0]=15;k.sanitize();
    CHECK(pso_unhex(pso_hex(k))==k);rejects([]{pso_unhex("0");});rejects([]{pso_unhex(std::string(240,'z'));});
    PsoManifest m;m.keys.insert(k);m.copies.insert({87,1});m.generation=7;const auto bytes=encode_manifest(m);
    PsoManifest decoded;std::string reason;CHECK(decode_manifest(bytes,decoded,reason));CHECK(decoded.keys==m.keys && decoded.copies==m.copies && decoded.generation==7);
    for(size_t n=0;n<bytes.size();++n)CHECK(!decode_manifest(std::span(bytes).first(n),decoded,reason));
    auto corrupt=bytes;corrupt.back()^=1;CHECK(!decode_manifest(corrupt,decoded,reason) && decoded.keys.empty());
    corrupt=bytes;corrupt[12]^=1;CHECK(!decode_manifest(corrupt,decoded,reason));
    PsoBytes old{'S','F','R','L','1','P','S','O'};
    for(auto value:{1u,translator_version,120u,1u})pso_wire::word(old,value);
    pso_wire::wide(old,XXH3_64bits(&k,120));const auto* raw=reinterpret_cast<const uint8_t*>(&k);old.insert(old.end(),raw,raw+120);
    CHECK(decode_manifest(old,decoded,reason) && decoded.keys.contains(k) && !decoded.generation);
    decoded.merge(m);CHECK(decoded.generation==7 && decoded.keys.size()==1 && decoded.copies.size()==1);
    const auto line="frame=5 key="+pso_hex(k)+" id=test source=draw\n";
    auto log=parse_pso_log("# sfr pso gaps v1 translator=9 manifest_generation=8 adapter=1234:5678\n"+line+line+
        "frame=6 key="+pso_hex(copy_log_key({87,1}))+" id=copy-87-1 source=blit\n");
    CHECK(log.keys.size()==1 && log.copies.size()==1 && log.generation==8);
    CHECK(parse_pso_log(line+"frame=6 key=abcd").keys.size()==1);rejects([]{parse_pso_log("nonsense\n");});
    CHECK(parse_pso_log(line+"# sfr pso gaps v1 translator=").keys.size()==1);
    const auto directory=std::filesystem::temp_directory_path()/("live-l4b-cpu-"+std::to_string(GetCurrentProcessId())+"-"+std::to_string(GetTickCount64()));
    CHECK(std::filesystem::create_directory(directory));const auto gap=directory/"gaps.txt";
    {PsoRecorder r(gap,true,7,0x10de,0x1234);r.record(5,k,"test","draw");r.record(6,k,"test","draw");}
    const auto first=read_pso_file(gap,4096);
    auto crash=first;const auto tail="frame=6 key="+pso_hex(copy_log_key({87,1}))+" id=copy-87-1 source=bli";
    crash.insert(crash.end(),tail.begin(),tail.end());write_pso_file(gap,crash);
    {PsoRecorder r(gap,true,8,0x10de,0x1234);r.record(7,k,"test","draw");r.record(8,copy_log_key({87,1}),"copy-87-1","blit");}
    CHECK(read_manifest(gap).keys.size()==1 && read_manifest(gap).copies.size()==1 && read_manifest(gap).generation==8);
    const std::string text(first.begin(),first.end());CHECK(text.starts_with("# sfr pso gaps v1 translator=9 manifest_generation=7 adapter=10de:1234\n"));
    CHECK(text.find("frame=",text.find("frame=")+1)==text.npos);
    write_pso_file(directory/"v2",bytes);CHECK(read_manifest(directory/"v2").generation==7);
    std::filesystem::remove_all(directory);
    LibraryIdentity identity{1,2,3,4,5,6,7,1,{1,2,3,4,5,6,7}};PsoBytes blob{1,2,3,4};
    auto library=encode_library(identity,7,blob);std::span<const uint8_t> payload;bool delta{};
    CHECK(decode_library(library,identity,7,payload,delta,reason) && !delta && std::equal(payload.begin(),payload.end(),blob.begin()));
    CHECK(decode_library(library,identity,8,payload,delta,reason) && delta);
    for(size_t offset=0;offset<108;++offset){auto invalid=library;invalid[offset]^=1;CHECK(!decode_library(invalid,identity,7,payload,delta,reason));}
    auto changed=identity;++changed.adapter.umd_version;CHECK(!decode_library(library,changed,7,payload,delta,reason));
    changed=identity;++changed.root;CHECK(!decode_library(library,changed,7,payload,delta,reason));
    for(size_t n=0;n<library.size();++n)CHECK(!decode_library(std::span(library).first(n),identity,7,payload,delta,reason));
    library.back()^=1;CHECK(!decode_library(library,identity,7,payload,delta,reason));
    std::mt19937 random(431);for(unsigned i=0;i<10000;++i) {
        auto key=k;key.raster=random();key.depth_format=20;key.depth=random();key.stencil_masks=random();key.blend_flags=random();key.blend.fill(random());key.sanitize();
        const auto a=describe(key,nullptr,false),b=describe(key,nullptr,false);CHECK(!std::memcmp(&a,&b,sizeof(a)));
        CHECK(a.SampleMask==UINT_MAX && a.SampleDesc.Count==key.samples && a.RTVFormats[0]==87 && a.pRootSignature==nullptr && a.Flags==0);
        CHECK(a.BlendState.RenderTarget[0].RenderTargetWriteMask==15);CHECK(pso_desc_hash(a)==pso_desc_hash(b));
    }
    auto a=describe(k,reinterpret_cast<ID3D12RootSignature*>(uintptr_t(1)),false),b=describe(k,reinterpret_cast<ID3D12RootSignature*>(uintptr_t(2)),false);
    CHECK(pso_desc_hash(a)==pso_desc_hash(b));
}
bool library_supported() {
    Microsoft::WRL::ComPtr<IDXGIFactory4> factory;CHECK(SUCCEEDED(CreateDXGIFactory2(0,IID_PPV_ARGS(&factory))));
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;CHECK(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))));
    Microsoft::WRL::ComPtr<ID3D12Device> device;CHECK(SUCCEEDED(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device))));
    Microsoft::WRL::ComPtr<ID3D12Device1> newer;D3D12_FEATURE_DATA_SHADER_CACHE support{};
    return SUCCEEDED(device.As(&newer)) && SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_CACHE,&support,sizeof(support))) && (support.SupportFlags&D3D12_SHADER_CACHE_SUPPORT_LIBRARY);
}
void blit_policy(Options options) {
    std::vector<std::byte> guest;
    options.texture_reader=[&](uint32_t,uint32_t length){return std::vector<std::byte>(length);};
    options.texture_writer=[&](uint32_t,uint64_t,std::span<const std::byte> bytes){guest.assign(bytes.begin(),bytes.end());};
    Device device(options);Stream stream;uint64_t skipped=0;
    const auto put=[](auto& bytes,uint32_t at,uint32_t v){v=__builtin_bswap32(v);std::memcpy(bytes.data()+at,&v,4);};
    std::array<std::byte,0x5E8C> shadow{};put(shadow,12616,0x71700000);
    const FetchWords fetch{2u|(1u<<22),0x20000u|6,3u|(3u<<13),0x688u<<1,0,1u<<9};
    const auto layout=texture_layout(texture_fetch(fetch));CHECK(layout);
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(10);
    for(uint64_t frame=1;;++frame) {
        Clear clear{};clear.flags=1;clear.color=0xff200000;clear.clip={0,0,1280,720};device.clear(clear);
        stream.push(c::Op::device,0,0x71600000,shadow);
        std::array<std::byte,52> header{};for(unsigned i=0;i<6;++i)put(header,28+4*i,fetch[i]);stream.push(c::Op::bytes,0xB000,0,header);
        std::array<std::byte,16> rect{};put(rect,8,4);put(rect,12,4);stream.push(c::Op::bytes,0xA000,0,rect);
        c::payload::Resolve resolve{};resolve.args[1]=1u<<26;resolve.args[2]=0xA000;resolve.args[3]=0xB000;stream.push(c::Op::resolve,resolve);stream.send(device);
        device.end_frame(frame);device.drain();const auto times=device.poll();CHECK(times.size()==1);const auto& t=times[0];
        skipped+=t.compilation.blits_skipped_not_ready;CHECK(t.targets.readiness_wait_ms<30);
        if(t.targets.resolve_blits)break;
        CHECK(std::chrono::steady_clock::now()<deadline);Sleep(10);
    }
    CHECK(skipped>0);device.readback_memory(0x20000,layout->guest_bytes);CHECK(!guest.empty());
    const auto pixels=texture_pixels(guest,*layout,0);CHECK(pixels[0]==std::byte{64} && pixels[3]==std::byte{255});
}
void warp(const std::filesystem::path& root,const std::string& mode) {
    std::filesystem::create_directories(root);
    const bool policy=mode=="skip" || mode=="wait" || mode=="blit_skip",timeout=mode=="timeout";
    // Policy modes must see a PSO still compiling at the first draw: no manifest precompile racing the delay.
    setting("CORE_LIVE_L4B",policy?"library,workers,policy,async_blit":"all");
    setting("CORE_LIVE_PSO_POLICY",mode=="wait"?"wait":"skip");setting("CORE_LIVE_PSO_WAIT_MS","2");
    setting("CORE_LIVE_PSO_WORKERS","3");setting("CORE_LIVE_PSO_WORKERS_PLAY","2");setting("CORE_LIVE_BOOT_TRANSLATE",mode=="missing"?"0":"1");
    setting("CORE_LIVE_BOOT_TIMEOUT_S",timeout?"0":"600");setting("CORE_LIVE_PSO_TEST_DELAY_MS",policy || timeout?"180":"0");
    setting("CORE_SHADER_CACHE",(root/"shader.cache").string());setting("CORE_PSO_LIBRARY",policy || timeout?"off":(root/"live.psolib").string());
    setting("CORE_PSO_MANIFEST",(root/"local.manifest").string());setting("CORE_PSO_MANIFEST_SHIPPED",(root/"shipped.manifest").string());
    setting("CORE_PSO_GAP_FILE",(root/"gaps.txt").string());setting("CORE_LIVE_PSO_RECORD",(root/(mode+".log")).string());setting("CORE_LIVE_PSO_LOG","1");
    const auto key=triangle_key();
    PsoManifest local,shipped;local.generation=2;shipped.generation=3;
    if(mode!="gap")local.keys.insert(key);shipped.copies.insert({87,0});shipped.copies.insert({87,1});
    if(mode=="delta"){auto extra=key;extra.write_mask[0]=7;local.keys.insert(extra);local.generation=4;}
    write_pso_file(root/"local.manifest",encode_manifest(local));write_pso_file(root/"shipped.manifest",encode_manifest(shipped));
    if(mode=="translate") {
        const auto assets=root/"assets";std::filesystem::create_directories(assets);
        write_pso_file(assets/"vs",fixture(true));write_pso_file(assets/"ps",fixture(false));
    } else if(mode!="missing") {
        ShaderLibrary library(root/"shader.cache",1,ShaderFormats::dxil);
        const auto vs=fixture(true),ps=fixture(false);CHECK(!library.cached(make_key(vs,{9})) || !library.cached(make_key(vs,{9}))->dxil.empty());
        library.get(make_key(vs,{9}),vs);library.get(make_key(ps,{9}),ps);library.get(make_key(ps,{13}),ps);
        CHECK(library.cached(make_key(vs,{9})));auto absent=make_key(vs,{9});++absent.hash;CHECK(!library.cached(absent));
    }
    Options options;options.warp=true;options.window=options.vsync=false;options.scale_x=options.scale_y=1;options.width=128;options.height=72;options.debug=0;
    if(policy || timeout || mode=="missing")options.pso_wait=mode=="wait";
    if(mode=="translate")options.asset_root=root/"assets";
    if(mode=="blit_skip"){blit_policy(options);return;}
    Timing first{},last{};
    {
        Device device(options);size_t progress_calls=0;device.prepare([&](size_t done,size_t total,double){CHECK(done<=total);++progress_calls;});
        CHECK(policy || progress_calls>0);
        Stream stream;stream.shader(0x1000,true);stream.shader(0x2000,false);
        std::array<std::byte,0x5E8C> shadow{};const auto put=[&](uint32_t at,uint32_t v){v=__builtin_bswap32(v);std::memcpy(shadow.data()+at,&v,4);};
        put(12872,0x1000);put(12868,0x2000);put(12616,0x71700000);put(12036,15);put(0x2938,0x10001);put(10572,0x43F);
        put(12832,std::bit_cast<uint32_t>(1280.f));put(12836,std::bit_cast<uint32_t>(720.f));put(12840,std::bit_cast<uint32_t>(1.f));
        put(1152+95*8,0x10003);put(1156+95*8,36|2);for(unsigned i=0;i<4;++i)put(6016+i*4,std::bit_cast<uint32_t>(.5f));
        stream.push(c::Op::device,0,0x71600000,shadow);
        const std::array<float,9> vertices{-.75f,-.75f,.25f,.75f,-.75f,.25f,0,.75f,.25f};auto raw=std::as_bytes(std::span(vertices));std::vector<std::byte> be(raw.begin(),raw.end());swap_endian(be,4);
        stream.push(c::Op::bytes,0x10000,5,be);
        uint64_t skipped=0;const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(15);
        for(uint64_t frame=1;;++frame) {
            Clear clear{};clear.flags=1;clear.color=0xff000000;clear.clip={0,0,1280,720};device.clear(clear);
            const unsigned draws=policy || timeout?100:1;
            for(unsigned n=0;n<draws;++n)stream.push(c::Op::draw,c::payload::Draw{{},0x71600000,4,0,3,0,0,0,0,0});
            stream.send(device);device.end_frame(frame);device.drain();const auto times=device.poll();CHECK(times.size()==1);last=times[0];if(frame==1)first=last;
            skipped+=last.draws_skipped_not_ready;
            if(options.pso_wait==false)CHECK(last.targets.readiness_wait_ms<30); // OS wait scheduling permits a little overshoot of the 2 ms budget.
            if(last.draws_submitted==draws)break;
            CHECK(std::chrono::steady_clock::now()<deadline);Sleep(10);
        }
        if(mode=="skip" || timeout)CHECK(skipped>0);
        if(mode=="wait")CHECK(!skipped && first.targets.readiness_wait_ms>=150);
        if(timeout)CHECK(first.compilation.boot_ms>0 && first.compilation.boot_ms<100);
        if(!policy && !timeout) {
            CHECK(first.compilation.boot_ms>0 && first.compilation.pso_precompiled>=2);
            CHECK(first.compilation.manifest_shader_missing==uint64_t(mode=="missing"));
            if(mode=="warm")CHECK(first.compilation.pso_library_hits==first.pso_count && !first.compilation.pso_library_misses && !first.pso_misses);
            if(mode=="seed" || mode=="rebuild" || mode=="translate")CHECK(first.compilation.pso_library_misses==first.pso_count && !first.compilation.pso_library_hits);
            if(mode=="delta")CHECK(first.compilation.pso_library_hits==3 && first.compilation.pso_library_misses==1 && first.pso_count==4);
            if(mode=="gap")CHECK(first.compilation.pso_unlisted==1 && first.pso_misses==1);
            else CHECK(!first.compilation.pso_unlisted);
        }
        auto image=device.readback(false);CHECK(image.bgra[(size_t(image.height/2)*image.width+image.width/2)*4]>240);
        write_pso_file(root/(mode+".image"),image.bgra);
    }
    if(!policy){const auto saved=read_manifest(root/"local.manifest");CHECK(saved.keys.contains(key) && saved.copies.size()==2);} // policy modes run without the manifest flag
    std::cout<<"WARP mode="<<mode<<" pso_count="<<first.pso_count<<" pso_precompiled="<<first.compilation.pso_precompiled<<" pso_library_hits="<<first.compilation.pso_library_hits<<" boot_ms="<<first.compilation.boot_ms<<'\n';
}
int main(int argc,char** argv) try {
    if(argc==1){cpu();return 0;}
    CHECK(argc==4 && std::string_view(argv[1])=="--warp");
    if(std::string_view(argv[3])=="probe") {
        for(const auto* name:{"live.psolib","shader.cache"})
            std::cout<<"cache "<<name<<'='<<ps_diagnostic_cache_path(shadow_gate_cache_path(std::filesystem::path(argv[2])/name)).string()<<'\n';
        const bool supported=library_supported();std::cout<<"WARP psolib "<<(supported?"supported":"unsupported")<<'\n';return supported?0:77;
    }
    warp(argv[2],argv[3]);return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
