// SPDX-License-Identifier: GPL-3.0-or-later
#include "shaders/shader_library.h"
#include "shaders/shadow_gate.h"
#include "shaders/container.h"
#include "shaders/asset_index.h"
#include "shaders/dxc.h"
#include "shaders/text_replace.h"
#include "shaders/legacy/loop_constants.h"
#include "private_shader_cases.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <xxhash.h>
#include <optional>

using namespace sfr::shaders;
void check(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
template<class F> void rejects(F work) {bool failed=false;try{work();}catch(const std::exception&){failed=true;}check(failed,"expected rejection");}
std::vector<uint8_t> fixture() {
    // A complete synthetic PS: export r0+r0 to color 0, no external constants.
    std::vector<uint8_t> bytes(160+24);
    auto set=[&](size_t at,uint32_t v){store_be32(bytes,at,v);};
    set(0,0x102a1100);set(4,160);set(8,24);set(16,80);set(24,36);
    set(36,0);set(40,24);set(64,1);
    set(80,32);set(84,28);set(88,28);bytes[112]=0;
    set(160,0x1001);set(164,0x2000);set(168,0);
    set(172,0xf8000);set(176,0);set(180,0xe0000000);
    return bytes;
}
std::vector<uint8_t> vertex_fixture() {
    auto bytes=fixture();bytes.resize(196);
    store_be32(bytes,0,0x102a1101);store_be32(bytes,8,36);store_be32(bytes,40,36);
    store_be32(bytes,64,1);store_be32(bytes,72,1);
    store_be32(bytes,160,0x12001);store_be32(bytes,164,0x2000);
    store_be32(bytes,172,31u<<20);store_be32(bytes,176,(57u<<16)|0xa88);store_be32(bytes,180,3);
    store_be32(bytes,184,0xf803e);store_be32(bytes,188,0);store_be32(bytes,192,0xe0000000);
    return bytes;
}
std::vector<uint8_t> gap_fixture(bool vertex,std::initializer_list<std::array<uint32_t,3>> instructions) {
    std::vector<uint8_t> bytes(512+12*(1+instructions.size()));
    auto set=[&](size_t at,uint32_t v){store_be32(bytes,at,v);};
    set(0,0x102a1100|uint32_t(vertex));set(4,512);set(8,uint32_t(bytes.size()-512));set(16,128);set(24,36);
    set(40,uint32_t(bytes.size()-512));if(!vertex)set(64,1);
    set(128,160);set(132,28);set(136,28);set(144,2);set(148,32);
    for(uint32_t i=0;i<2;++i) {
        size_t at=164+20*i;set(at,80+16*i);set(at+4,(2u<<16)|(i ? 8:0));
        set(at+8,(i ? 4u:1u)<<16);set(at+12,120);
        const char* name=i ? "array":"single";std::copy(name,name+std::strlen(name),bytes.begin()+212+16*i);
    }
    set(512,1|(uint32_t(instructions.size())<<12));set(516,0x2000);
    size_t at=524;for(auto words:instructions)for(uint32_t word:words){set(at,word);at+=4;}
    return bytes;
}

void gap_tests() {
    for(const auto& input:{std::string{},std::string("aaaaa"),std::string("ab x ab ab"),std::string(32768,'a')})
        for(const auto& from:{std::string("a"),std::string("aa"),std::string("ab"),std::string("absent")})
            for(const auto& to:{std::string{},std::string("a"),std::string("aa"),std::string("abcdef")}) {
                auto expected=input,actual=input;
                for(size_t at=0;(at=expected.find(from,at))!=std::string::npos;at+=to.size())expected.replace(at,from.size(),to);
                replace_all(actual,from,to);check(actual==expected,"linear replacement changed output");
            }
    std::string expanded(1u<<20,'a');const auto start=std::chrono::steady_clock::now();
    replace_all(expanded,"a","abcdef");
    check(std::chrono::steady_clock::now()-start<std::chrono::seconds(1),"expanding replacement exceeded linear-work budget");
    check(expanded.size()==(6u<<20) && expanded.starts_with("abcdef") && expanded.ends_with("abcdef"),"expanding replacement extent");
    auto loops=sfr::add_loop_constants("struct Interpolators {};\nvoid f() {\n\tint aL = 0;\n int n = i16.x;\n}\n");
    check(loops && loops->find("int4 i16 = g_LoopConstants[0];")!=std::string::npos,"pixel loop upload slot");
    // The second constant is absolute even though the first is a0-relative.
    auto relative=gap_fixture(false,{{0xc80f8000,0xa0000000,0x2b080000}});
    auto hlsl=translate_hlsl(relative,{});
    check(hlsl.source.find("array(0 + a0)")!=std::string::npos,"first constant addressing mode");
    check(hlsl.source.find("single.")!=std::string::npos,"absolute singleton beside a relative array");
    check(hlsl.reflection.floats.size()==2 && hlsl.reflection.floats[0].first==0 && hlsl.reflection.floats[0].count==1 &&
        hlsl.reflection.floats[1].first==8 && hlsl.reflection.floats[1].count==4,"literal identifier and relative array reflection");
    check(!translate(relative,{}).spirv.empty(),"relative/absolute mixed constants compile");
    // With const1 relative, the first constant remains absolute.
    store_be32(relative,528,0x60000000);store_be32(relative,532,0x2b000800);
    hlsl=translate_hlsl(relative,{});
    check(hlsl.source.find("array(0 + a0)")!=std::string::npos,"second constant addressing mode");
    check(!translate(relative,{}).dxil.empty(),"second relative constant compiles");
    auto absolute=relative;store_be32(absolute,528,0x20000000);
    hlsl=translate_hlsl(absolute,{});
    check(hlsl.source.find("array(0)")!=std::string::npos && hlsl.reflection.floats.size()==2 &&
        hlsl.reflection.floats[1].first==8 && hlsl.reflection.floats[1].count==1,"absolute array index reflection");

    auto kill=gap_fixture(false,{{0xc8000000,0,0xf8000000},{0xc80f8000,0,0xe0000000}});
    store_be32(kill,64,0x21);
    hlsl=translate_hlsl(kill,{});check(hlsl.source.find("clip(any(")!=std::string::npos,"kill retained");
    check(!translate(kill,{}).spirv.empty(),"discard metadata compiles in both formats");
    auto invalid=fixture();store_be32(invalid,64,0x21);rejects([&]{translate_hlsl(invalid,{});});
    store_be32(kill,64,0x41);rejects([&]{translate_hlsl(kill,{});});

    auto one_d=gap_fixture(false,{{0x02080001,0x0f1ff688,0x00020000},{0xc80f8000,0,0xe0000000}});
    store_be32(one_d,168,3u<<16);store_be32(one_d,512,0x12001);
    hlsl=translate_hlsl(one_d,{});
    check(hlsl.source.find("float2((r0.x) / sfrWidth + 1 / sfrWidth, 0.5)")!=std::string::npos,"1D unnormalized coordinate and half-texel offset");
    check(!translate(one_d,{}).spirv.empty(),"1D explicit texture compiles in both formats");

    auto memory=gap_fixture(true,{{0xc80f8020,0,0xe0000000}});
    try {translate_hlsl(memory,{});throw std::runtime_error("memory export accepted without an ABI");}
    catch(const std::invalid_argument&){throw;}
    catch(const std::runtime_error& e) {
        check(std::string_view(e.what()).find("unsupported memory export:")==0,"precise memory export diagnostic");
    }

    auto texture=gap_fixture(true,{{0xfc080018,0x8f1fffff,0x80000000},
        {0x11084001,0xaf1ff688,0x80004000},{0xc80f803e,0,0xe0000000}});
    // CTAB s0 corresponds to hardware tf16 in these vertex containers.
    store_be32(texture,168,3u<<16);store_be32(texture,176,120);
    store_be32(texture,512,0x53001);
    hlsl=translate_hlsl(texture,{});
    check(hlsl.source.find("sfrTextureLod = r0.w;")!=std::string::npos,"setTexLOD component");
    check(hlsl.source.find("if (p0) {")!=std::string::npos,"texture predication");
    check(hlsl.source.find("float2(r0.x, r0.y), sfrTextureLod)")!=std::string::npos,"explicit vertex texture LOD");
    check(hlsl.reflection.textures==std::vector<uint32_t>{16},"physical texture slot reflection");
    check(!translate(texture,{}).dxil.empty(),"vertex texture compiles in both formats");
    auto base_lod=texture;store_be32(base_lod,540,0x0f1ff688);
    check(translate_hlsl(base_lod,{}).source.find("float2(r0.x, r0.y), 0.0)")!=std::string::npos,"vertex base LOD");
    auto unsupported=texture;store_be32(unsupported,544,0x8000c000);
    rejects([&]{translate_hlsl(unsupported,{});});
    auto cache=std::filesystem::current_path()/("shader-texture-"+std::to_string(GetCurrentProcessId())+".cache");
    const auto path=shadow_gate_cache_path(cache);
    std::filesystem::remove(path);auto key=make_key(texture);
    {ShaderLibrary library(cache);library.get(key,texture);}
    {ShaderLibrary library(cache);check(library.stats().loaded==1,"physical texture slot cache load");
        check(library.get(key,texture)->reflection.textures==std::vector<uint32_t>{16},"texture reflection round trip");}
    std::filesystem::remove(path);
}

void private_case_tests() {
    const auto parse=[](const std::string& text){std::istringstream in(text);return parse_private_shader_cases(in);};
    const auto cases=parse("# synthetic selectors\n16 a1 loop\n48 b2 pixel\n96 c3 vertex\n256 d4 budget 96 24\n");
    check(cases.size()==4 && cases[0].offset==16 && cases[0].hash==0xa1 && cases[3].bytes==96 && cases[3].code_bytes==24,"private case fields");
    for(const auto text:{"", "4 zz loop", "-1 a1 loop", "18446744073709551616 a1 loop", "4 a1 other", "4 a1", "4 a1 loop extra",
                        "4 a1 budget", "4 a1 budget 96 25", "4 a1 budget 16 4", "4 a1 budget 64 68", "4 a1 loop\n4 b2 pixel", "4 a1 loop\n8 a1 vertex"})
        rejects([&]{parse(text);});
    const auto source=fixture();std::vector<uint8_t> image(16);image.insert(image.end(),source.begin(),source.end());
    check(std::ranges::equal(private_shader_source(image,cases[0]),source),"private case bounded source");
    auto bad=cases[0];bad.offset=image.size()+1;rejects([&]{private_shader_source(image,bad);});
    bad.offset=image.size()-8;rejects([&]{private_shader_source(image,bad);});
    image.pop_back();rejects([&]{private_shader_source(image,cases[0]);});
}
void corpus_gap_tests(const std::filesystem::path& path,const std::vector<PrivateShaderCase>& entries) {
    const auto count=[&](std::string_view role){return std::count_if(entries.begin(),entries.end(),[&](const auto& e){return e.role==role;});};
    check(count("loop")==2 && count("pixel")==5 && count("vertex")==2,"private gap cases require two loop, five pixel and two vertex shaders");
    std::ifstream file(path,std::ios::binary);check(bool(file),"cannot open decoded image");
    std::vector<uint8_t> image((std::istreambuf_iterator<char>(file)),{});
    check(file.eof() || !file.fail(),"decoded image read failed");
    size_t controls=0;
    for(const auto& entry:entries) {
        if(entry.role=="budget")continue;
        auto source=private_shader_source(image,entry);auto key=make_key(source);
        check(key.hash==entry.hash,"corpus shader identity mismatch");
        check(key.type==(entry.role=="vertex"?ShaderType::vertex:ShaderType::pixel),"corpus shader stage mismatch");
        auto result=translate(source,{});
        check(!result.dxil.empty() && !result.spirv.empty(),"new corpus shader dual validation");
        if(key.type==ShaderType::pixel) {
            auto control=std::vector<uint8_t>(source.begin(),source.end());
            size_t outputs=be32(control,24)+28;store_be32(control,outputs,be32(control,outputs)&~32u);
            check(translate_hlsl(source,{}).source==translate_hlsl(control,{}).source,"discard metadata changed emitted semantics");
            auto baseline=translate(control,{});
            check(result.dxil==baseline.dxil && result.spirv==baseline.spirv,"discard control bytecode equivalence");
            if(entry.role=="loop") {
                auto hlsl=translate_hlsl(source,{});
                check(hlsl.source.find("sfrLoopCount < i16.x; ++sfrLoopCount, aL += i16.z")!=std::string::npos,"pixel loop count/start/step");
                check(hlsl.source.find("if (!p0) break;")!=std::string::npos,"pixel loop predicated break");
                check(result.reflection.integers.size()==1 && result.reflection.integers[0].first==16,"pixel loop reflection");
            }
            ++controls;
        } else {
            check(result.reflection.textures==std::vector<uint32_t>({16,17}) ||
                  result.reflection.textures==std::vector<uint32_t>({16}),"vertex corpus physical texture slots");
        }
    }
    check(controls==7,"pixel corpus control count");
    std::cout<<"new corpus shaders validated=9 pixel metadata controls byte-identical=7 vertex texture validation=2\n";
}
std::vector<uint8_t> compressed_fixture(const std::vector<uint8_t>& source) {
    // One XCTD block containing a valid uncompressed LZX block. No game bytes.
    const uint32_t n=uint32_t(source.size());std::vector<uint8_t> bytes(22+16+n);
    store_be32(bytes,0,0x0ff512ed);store_be32(bytes,4,0x01000000);
    store_be32(bytes,12,64);store_be32(bytes,16,n<<12);
    bytes[20]=uint8_t((16+n)>>8);bytes[21]=uint8_t(16+n);
    uint16_t first=0x3000|(n>>12),second=uint16_t(n<<4);
    bytes[22]=uint8_t(first);bytes[23]=uint8_t(first>>8);bytes[24]=uint8_t(second);bytes[25]=uint8_t(second>>8);
    bytes[26]=bytes[30]=bytes[34]=1;
    std::copy(source.begin(),source.end(),bytes.begin()+38);return bytes;
}
// BOOT2: shader asset index (scan equivalence, round trip, direct reads, stale/corrupt fallbacks).
void asset_index_tests(const std::vector<uint8_t>& ps,const std::vector<uint8_t>& vs) {
    const auto dir=std::filesystem::current_path()/("asset-index-test-"+std::to_string(GetCurrentProcessId()));
    std::filesystem::remove_all(dir);std::filesystem::create_directories(dir/"assets/sub");
    const auto write=[](const std::filesystem::path& p,const std::vector<uint8_t>& b){std::ofstream o(p,std::ios::binary|std::ios::trunc);o.write(reinterpret_cast<const char*>(b.data()),std::streamsize(b.size()));};
    std::vector<uint8_t> raw(64,0xAB);raw.insert(raw.end(),vs.begin(),vs.end());raw.resize(raw.size()+12,0);raw.insert(raw.end(),ps.begin(),ps.end());raw.resize(raw.size()+8,0x11);
    auto pixel2=ps;store_be32(pixel2,12,7);  // a distinct key inside the packed file
    write(dir/"assets/a.bin",raw);write(dir/"assets/sub/b.pak",compressed_fixture(pixel2));write(dir/"assets/c.txt",{1,2,3,4,5});
    const auto root=dir/"assets";
    AssetIndex index;const auto scanned=scan_shaders(root,{9},&index);const auto plain=extract_shaders(root,{9});
    check(scanned.size()==3 && plain.size()==3,"scan finds raw and packed containers");
    for(size_t i=0;i<3;++i)check(scanned[i].key==plain[i].key && scanned[i].microcode==plain[i].microcode,"indexed scan equals extract_shaders");
    check(index.files.size()==2 && index.entries.size()==3,"index lists only shader files");
    check(index.files[0].path=="a.bin" && index.files[0].packing==AssetPacking::raw && index.files[1].path=="sub/b.pak" && index.files[1].packing==AssetPacking::xctd,"index file records");
    check(index.entries[0].offset==64 && index.entries[0].size==vs.size() && index.entries[0].type==ShaderType::vertex,"index entry offset/size/type");
    check(index.fingerprint==list_assets(root).fingerprint,"scan fingerprint equals listing");
    const auto bytes=encode_asset_index(index);
    for(const auto& s:scanned)check(std::search(bytes.begin(),bytes.end(),s.microcode.begin(),s.microcode.end())==bytes.end(),"index carries no shader bytes");
    AssetIndex back;std::string reason;check(decode_asset_index(bytes,back,reason) && back==index,"index round trip");
    auto bad=bytes;bad.back()^=1;check(!decode_asset_index(bad,back,reason) && reason.find("checksum")!=std::string::npos,"index checksum");
    bad=bytes;bad.pop_back();check(!decode_asset_index(bad,back,reason),"truncated index");
    bad=bytes;bad[0]='X';check(!decode_asset_index(bad,back,reason),"index magic");
    AssetIndex escape=index;escape.files[0].path="../x";auto escaped=encode_asset_index(escape);check(!decode_asset_index(escaped,back,reason),"index path escape");
    const auto shipped=dir/"shipped.index",local=dir/"cache/local.index";write(shipped,bytes);
    {   // Shipped index: every key reads back by direct access, no scan, no local write.
        ShaderAssets assets(root,{9},{shipped,local,true});
        for(const auto& s:scanned){auto m=assets.find(s.key);check(m && *m==s.microcode,"indexed read equals scan");}
        auto absent=scanned[0].key;absent.hash^=1;check(!assets.find(absent),"absent key");
        const auto st=assets.stats();check(st.mode=="shipped" && st.reads==3 && !st.fallbacks && !st.local_written && !std::filesystem::exists(local),"shipped index used");
    }
    {   // Any options bit pattern finds the same container.
        ShaderAssets assets(root,{9},{shipped,local,true});auto k=scanned[1].key;k.options.bits=13;check(assets.find(k).has_value(),"options ignored by lookup");
    }
    {   // No index: scan once, then write a local index that the next launch uses.
        ShaderAssets assets(root,{9},{dir/"missing.index",local,true});
        check(assets.find(scanned[2].key).has_value() && assets.stats().mode=="scan" && assets.stats().local_written,"fallback scan writes local index");
        ShaderAssets again(root,{9},{dir/"missing.index",local,true});
        check(again.find(scanned[2].key).has_value() && again.stats().mode=="local","local index used next launch");
    }
    {   // Index off: always scans and writes nothing.
        std::filesystem::remove(local);ShaderAssets assets(root,{9},{shipped,local,false});
        check(assets.find(scanned[0].key).has_value() && assets.stats().mode=="scan" && !std::filesystem::exists(local),"index off scans");
    }
    // Stale: an added file changes the fingerprint, so the shipped index is rejected before any read.
    write(root/"new.bin",{9,9,9,9});
    {
        ShaderAssets assets(root,{9},{shipped,local,true});
        check(assets.find(scanned[0].key).has_value(),"stale index still finds through scan");
        const auto st=assets.stats();check(st.mode=="scan" && st.reason.find("fingerprint")!=std::string::npos && st.local_written,"stale fingerprint falls back");
    }
    std::filesystem::remove(root/"new.bin");
    // Same size, changed content (fingerprint equal): the hash check rejects the read and rescans.
    auto altered=raw;altered[64+vs.size()+12+112]=uint8_t(0x41);  write(root/"a.bin",altered);  // constant table name: still a valid container
    {
        ShaderAssets assets(root,{9},{shipped,local,true});
        std::optional<std::vector<uint8_t>> m;
        try {m=assets.find(scanned[1].key);}catch(const std::exception&){}  // the altered bytes may no longer validate
        const auto st=assets.stats();check(st.fallbacks==1,"hash mismatch falls back to scan");
        check(!m || XXH64(m->data(),m->size(),0)==scanned[1].key.hash,"never returns bytes with a different hash");
    }
    // A corrupt shipped index with a valid local index uses the local one.
    write(root/"a.bin",raw);std::filesystem::remove(local);write(local,bytes);bad=bytes;bad[bad.size()/2]^=1;write(shipped,bad);
    {
        ShaderAssets assets(root,{9},{shipped,local,true});
        check(assets.find(scanned[0].key).has_value() && assets.stats().mode=="local" && assets.stats().reason.find("shipped")!=std::string::npos,"corrupt shipped index uses local");
    }
    std::filesystem::remove_all(dir);
}

int main(int argc,char** argv) try {
    if(argc>2)throw std::invalid_argument("usage: shader_test [decoded default.xex image.bin]");
    private_case_tests();
    if(argc==2) {
        const auto cases=read_private_shader_cases();
        if(!cases || !*argv[1] || !std::filesystem::exists(argv[1])) {
            std::cout<<"SKIP shader gap corpus: supply a decoded image and SFR_PRIVATE_SHADER_CASES\n";return 77;
        }
        corpus_gap_tests(argv[1],*cases);
        return 0;
    }
    gap_tests();
    auto source=fixture();auto key=make_key(source);
    check(key.type==ShaderType::pixel,"fixture stage");check(key==make_key(source),"stable key");
    check(key!=make_key(source,{0}),"options must affect key");
    auto wrong=source;wrong.resize(35);rejects([&]{make_key(wrong);});
    wrong=source;store_be32(wrong,24,0xfffffff0);rejects([&]{make_key(wrong);});
    wrong=source;store_be32(wrong,160,0x7001);rejects([&]{make_key(wrong);});
    wrong=source;store_be32(wrong,160,1);check(validate_container(wrong).instructions.empty(),"empty exec-end terminator");
    rejects([&]{make_key(source,{16});});
    auto packed=compressed_fixture(source);
    check(unpack_xctd(packed)==source,"XCTD/LZX round trip");
    auto truncated=packed;truncated.pop_back();rejects([&]{unpack_xctd(truncated);});
    std::vector<uint8_t> raw(16);store_be32(raw,0,0x0ff512ed);store_be32(raw,12,32);
    raw.insert(raw.end(),source.begin(),source.end());check(unpack_xctd(raw)==source,"raw XCTD payload");
    auto vertex=vertex_fixture();auto vertex_key=make_key(vertex);
    const auto planned=reflect_vertex_fetches(vertex);
    check(planned.size()==1 && planned[0].slot==93 && planned[0].format==57 && planned[0].stride_words==3,"input planning without HLSL translation");
    rejects([&]{reflect_vertex_fetches(std::span(vertex).first(35));});
    asset_index_tests(source,vertex);
    auto alias=vertex;store_be32(alias,12,36);auto alias_key=make_key(alias);
    check(alias_key!=vertex_key,"container metadata remains part of key");
    std::filesystem::path cache=std::filesystem::current_path()/("shader-test-"+std::to_string(GetCurrentProcessId())+".cache");
    const auto path=shadow_gate_cache_path(cache);
    std::filesystem::remove(path);
    {
        ShaderLibrary library(cache);std::vector<std::shared_ptr<const TranslatedShader>> values(12);
        std::vector<std::exception_ptr> errors(12);std::vector<std::thread> threads;
        for(size_t i=0;i<values.size();++i)threads.emplace_back([&,i]{try{values[i]=library.get(key,source);}catch(...){errors[i]=std::current_exception();}});
        for(auto& t:threads)t.join();for(auto& e:errors)if(e)std::rethrow_exception(e);
        for(auto& value:values)check(value==values[0],"single-flight result identity");
        check(!values[0]->dxil.empty() && !values[0]->spirv.empty(),"both host formats");
        check(library.stats().translated==1,"same key translated more than once");
        auto result=library.prewarm({{key,source,"fixture"},{key,source,"duplicate"}}).get();
        check(result.succeeded==2 && result.failures.empty(),"background prewarm");
        auto bad=key;bad.hash^=1;rejects([&]{library.get(bad,source);});
        auto vs=library.get(vertex_key,vertex);
        check(vs->reflection.vertex_fetches.size()==1 && vs->reflection.fetch_descriptor_bytes==48,"raw fetch reflection");
        const auto& fetch=vs->reflection.vertex_fetches[0];
        check(fetch.slot==93 && fetch.format==57 && fetch.stride_words==3,"raw fetch instruction metadata");
        auto equivalent=library.get(alias_key,alias);
        check(equivalent->dxil==vs->dxil && equivalent->spirv==vs->spirv,"identical HLSL program changed bytecode");
        check(library.stats().compiled==2 && library.stats().translated==3,"identical HLSL compiled again");
    }
    {
        // Reproduce the v1 header around the same dual-format records.
        std::fstream file(path,std::ios::in|std::ios::out|std::ios::binary);std::array<uint8_t,40> header;
        file.read(reinterpret_cast<char*>(header.data()),header.size());check(bool(file),"legacy cache header read");
        header[8]=1;const auto sum=XXH64(header.data(),32,0);
        for(unsigned i=0;i<8;++i)header[32+i]=uint8_t(sum>>(8*i));
        file.seekp(0);file.write(reinterpret_cast<const char*>(header.data()),header.size());check(bool(file),"legacy cache header write");
    }
    {
        auto legacy=cache;legacy+=L".lazy";const auto legacy_path=shadow_gate_cache_path(legacy);std::filesystem::copy_file(path,legacy_path);
        {
            ShaderLibrary library(legacy,1,ShaderFormats::dxil,true);
            check(library.stats().loaded==3 && library.cached(key) && library.cached(vertex_key),"lazy legacy cache header");
            check(!library.stats().translated,"lazy legacy hits must not compile");
        }
        std::filesystem::remove(legacy_path);
    }
    {
        ShaderLibrary library(cache);check(library.stats().loaded==3,"cache round trip");
        check(!library.get(key,source)->reflection.fetch_descriptor_bytes,"pixel raw reflection");
        check(library.stats().translated==0,"disk hit compiled again");
        auto vs=library.get(vertex_key,vertex);
        check(vs->reflection.vertex_fetches.at(0).slot==93 && vs->reflection.fetch_descriptor_bytes==48,"fetch reflection cache round trip");
    }
    {
        ShaderLibrary library(cache,1,ShaderFormats::dxil);
        validate_dxil(library.get(vertex_key,vertex)->dxil);
        check(library.stats().loaded==3 && !library.stats().translated && !library.stats().compiled,"DXIL reader must reuse a dual-format prewarm");
    }
    auto corrupt=[&](size_t offset) {std::fstream file(path,std::ios::in|std::ios::out|std::ios::binary);file.seekg(offset);char v;file.get(v);file.seekp(offset);file.put(v^1);};
    corrupt(12);
    {ShaderLibrary library(cache);check(library.stats().rebuilt && !library.stats().loaded,"old cache trusted");library.get(key,source);}
    corrupt(70);
    {ShaderLibrary library(cache);check(library.stats().rebuilt && !library.stats().loaded,"corrupt cache trusted");library.get(key,source);}
    std::filesystem::resize_file(path,std::filesystem::file_size(path)-3);
    {ShaderLibrary library(cache);check(library.stats().rebuilt && !library.stats().loaded,"torn record trusted");}
    std::filesystem::remove(path);
    {
        ShaderLibrary library(cache,1,ShaderFormats::dxil);
        auto result=library.prewarm({{key,source,"DXIL fixture"},{vertex_key,vertex,"DXIL vertex"}}).get();
        check(result.succeeded==2 && result.failures.empty(),"DXIL-only prewarm");
        auto shader=library.get(key,source);validate_dxil(shader->dxil);
        check(shader->spirv.empty() && shader->spirv_ms==0,"DXIL-only miss must not compile SPIR-V");
    }
    {
        ShaderLibrary library(cache,1,ShaderFormats::dxil);
        auto shader=library.get(key,source);validate_dxil(shader->dxil);
        check(shader->spirv.empty() && library.stats().loaded==2 && !library.stats().translated && !library.stats().compiled,"DXIL-only warm cache must bypass translation and compilation");
    }
    {
        ShaderLibrary library(cache,1,ShaderFormats::dxil_and_spirv,true);check(!library.stats().rebuilt,"DXIL-only cache must remain valid for dual-format consumers");
        auto shader=library.get(key,source);validate_dxil(shader->dxil);
        check(!shader->spirv.empty() && library.stats().compiled==1,"dual-format miss must upgrade a DXIL-only entry");
    }
    {
        ShaderLibrary library(cache);check(library.stats().loaded==1 && !library.stats().rebuilt,"SPIR-V upgrade must reload without duplicate-key rebuild");
        check(!library.get(key,source)->spirv.empty() && !library.stats().translated,"upgraded cache hit");
    }
    {
        ShaderLibrary library(cache,1,ShaderFormats::dxil);
        check(library.stats().loaded==2 && !library.stats().rebuilt,"SPIR-V upgrade must retain unrelated DXIL records");
    }
    {
        ShaderLibrary library(cache,1,ShaderFormats::dxil,true);
        check(library.stats().loaded==2 && !library.stats().rebuilt,"lazy cache index");
        check(library.cached(key) && library.cached(vertex_key),"lazy validated hits");
        check(!library.stats().translated && !library.stats().compiled,"lazy hits must not compile");
    }
    corrupt(size_t(std::filesystem::file_size(path)-1));
    {
        ShaderLibrary library(cache,1,ShaderFormats::dxil,true);
        check(library.stats().loaded==2 && !library.stats().rebuilt,"lazy index defers payload validation");
        check(!library.cached(key) && library.stats().rebuilt,"lazy corrupt payload must never escape validation");
        validate_dxil(library.get(key,source)->dxil);
        check(library.stats().translated==1,"lazy corruption falls back to compilation");
    }
    {
        ShaderLibrary library(cache,1,ShaderFormats::dxil,true);
        check(library.cached(key) && library.stats().loaded==1 && !library.stats().rebuilt,"lazy rebuild round trip");
    }
    std::filesystem::resize_file(path,std::filesystem::file_size(path)-1);
    {ShaderLibrary library(cache,1,ShaderFormats::dxil,true);check(library.stats().rebuilt && !library.cached(key),"lazy torn extent");}
    std::filesystem::remove(path);
    std::cout<<"shader key, validator, dual compiler, single-flight, prewarm and cache tests passed\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
