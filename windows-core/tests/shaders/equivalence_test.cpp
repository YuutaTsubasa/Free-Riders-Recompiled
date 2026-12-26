// SPDX-License-Identifier: GPL-3.0-or-later
#include "shaders/dxc.h"
#include "reference/resolution_shader_source.h"
#include "shaders/container.h"
#include "private_shader_cases.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <iomanip>
#include <fstream>
#include <iostream>
#include <mutex>
#include <thread>

using namespace sfr::shaders;
std::vector<uint8_t> read(const std::filesystem::path& path) {
    std::ifstream file(path,std::ios::binary);if(!file)throw std::runtime_error("cannot read "+path.string());
    return {(std::istreambuf_iterator<char>(file)),{}};
}
void replace(std::string& text,const std::string& from,const std::string& to) {
    auto at=text.find(from);if(at==std::string::npos)throw std::runtime_error("missing old header anchor");text.replace(at,from.size(),to);
}
std::string old_common() {
    auto bytes=read(SFR_COMMON_HLSL);std::string text=sfr::resolution_shader_header({bytes.begin(),bytes.end()});
    const std::string anchor="uint g_conditionalRenderingIndex : packoffset(c19.w);";
    std::string extension=anchor;
    for(const char* field:{"float2 g_ScreenSpaceScale : packoffset(c20.x);","float2 g_ResolvedTextureScale : packoffset(c20.z);",
                          "float2 g_ScreenSpaceOffset : packoffset(c21.x);","float g_ProjectionXScale : packoffset(c21.z);"})
        extension+=" "+std::string(1,char(92))+"\n    "+field;
    replace(text,anchor,extension);
    replace(text,"    uint64_t SharedConstants;","    uint64_t SharedConstants;\n    uint64_t VertexPalette;\n    uint64_t LoopConstants;");
    return text;
}
void old_epilogue(std::string& text) {
    const auto at=text.rfind("\tif (g_ClipPlaneEnabled)");
    if(at==std::string::npos)throw std::runtime_error("missing old vertex epilogue");
    text.insert(at,"\tif (any(g_ScreenSpaceScale != 0.0)) output.oPos.xy = output.oPos.xy * g_ScreenSpaceScale"
        " + float2(-1.0, 1.0) * output.oPos.w + g_ScreenSpaceOffset * output.oPos.w;\n"
        "\telse if (g_ScreenSpaceOffset.y != 0.0 && output.oPos.w == 1.0) output.oPos.x = output.oPos.x * g_ScreenSpaceOffset.y + g_ScreenSpaceOffset.x * output.oPos.w;\n"
        "\telse if (g_ProjectionXScale != 0.0 && output.oPos.w != 1.0) output.oPos.x *= g_ProjectionXScale;\n");
}
struct Entry {ShaderKey key;std::vector<uint8_t> source,dxil;uint32_t mask;};
int main(int argc,char** argv) try {
    const bool budget=(argc==3 || argc==4) && std::string_view(argv[1])=="--translation-budget";
    const bool output=(argc==3 || argc==4) && std::string_view(argv[1])=="--translation-output";
    if(argc!=2 && !budget && !output)throw std::invalid_argument("usage: shader_equivalence_test [--translation-budget|--translation-output] <old shaders.pack> [decoded image.bin]");
    const int pack_arg=budget || output?2:1;
    if (!*argv[pack_arg] || !std::filesystem::is_regular_file(argv[pack_arg]) ||
        (argc==4 && *argv[3] && !std::filesystem::is_regular_file(argv[3]))) {
        std::cout<<"SKIP shader translation corpus: supply SFR_SHADER_PACK and any requested SFR_SHADER_IMAGE\n"; return 77;
    }
    auto pack=read(argv[budget || output?2:1]);size_t at=0;
    auto take=[&](size_t n) {if(n>pack.size()-at)throw std::runtime_error("truncated old shader pack");auto value=std::span(pack).subspan(at,n);at+=n;return value;};
    auto word=[&] {auto v=take(4);return uint32_t(v[0])|uint32_t(v[1])<<8|uint32_t(v[2])<<16|uint32_t(v[3])<<24;};
    auto magic=take(8);if(std::string_view(reinterpret_cast<const char*>(magic.data()),8)!="SFRSHPK2" || word()!=12)throw std::runtime_error("old pack format/ABI mismatch");
    uint32_t count=word();std::vector<Entry> entries;
    for(uint32_t i=0;i<count;++i) {
        uint32_t stage=word(),mask=word(),ns=word(),nd=word(),np=word(),nr=word();
        auto source=take(ns),dxil=take(nd);take(np);take(nr);auto key=make_key(source,{0});
        if(uint32_t(key.type)!=stage)throw std::runtime_error("old pack stage mismatch");
        entries.push_back({key,{source.begin(),source.end()},{dxil.begin(),dxil.end()},mask});
    }
    if(at!=pack.size())throw std::runtime_error("old pack trailing data");
    if(budget || output) {
        if(argc==4 && *argv[3]) {
            const auto cases=read_private_shader_cases();
            if(!cases) {std::cout<<"SKIP embedded shader corpus: supply SFR_PRIVATE_SHADER_CASES\n";return 77;}
            if(std::count_if(cases->begin(),cases->end(),[](const auto& e){return e.role=="budget";})!=1)
                throw std::runtime_error("private shader cases require one budget shader");
            const auto& selected=*std::find_if(cases->begin(),cases->end(),[](const auto& e){return e.role=="budget";});
            const auto image=read(argv[3]);auto source=private_shader_source(image,selected);auto key=make_key(source,{0});
            if(key.hash!=selected.hash || key.type!=ShaderType::pixel || source.size()!=selected.bytes || validate_container(source).code.size()*4!=selected.code_bytes)
                throw std::runtime_error("M7 budget shader identity/extent mismatch");
            entries.push_back({key,{source.begin(),source.end()},{},0});
        }
        if(entries.empty())throw std::runtime_error("empty shader corpus");
        if(output) {
            std::array<bool,2> validated_texture{};
            for(const auto& e:entries)for(uint32_t options:{0u,1u,9u,13u}) {
                if(options==13 && e.key.type==ShaderType::vertex)continue;
                for(bool specialize:{false,true}) {
                    auto hlsl=translate_hlsl(e.source,{options},specialize);
                    // Both text emitters can agree on invalid HLSL; compile a live texture fetch per stage too.
                    auto& validated=validated_texture[uint32_t(e.key.type)];
                    if(options==9 && specialize && !validated && hlsl.source.find("sfrSample *=")!=std::string::npos) {
                        const auto profile=e.key.type==ShaderType::vertex?L"vs_6_0":L"ps_6_0";
                        compile_hlsl(hlsl.source,profile,false);compile_hlsl(hlsl.source,profile,true);validated=true;
                    }
                    auto key=e.key;key.options.bits=options;
                    std::cout<<key_string(key)<<' '<<specialize<<' '<<hlsl.source.size()<<'\n'<<hlsl.source<<'\n';
                }
            }
            if(!validated_texture[uint32_t(ShaderType::pixel)])throw std::runtime_error("text test lacks a live texture fetch");
            return 0;
        }
        std::array<const Entry*,2> largest{};
        for(const auto& e:entries) {
            auto& prior=largest[uint32_t(e.key.type)];
            if(!prior || validate_container(e.source).code.size()>validate_container(prior->source).code.size())prior=&e;
        }
        std::vector<double> times;
        std::cout<<std::fixed<<std::setprecision(3);
        for(const auto& e:entries)for(uint32_t options:{9u,13u}) {
            if(options==13 && e.key.type==ShaderType::vertex)continue;
            const auto start=std::chrono::steady_clock::now();auto hlsl=translate_hlsl(e.source,{options});
            const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            auto key=e.key;key.options.bits=options;times.push_back(ms);
            if(hlsl.source.empty())throw std::runtime_error("empty translated HLSL");
            std::cout<<"SHADER "<<key_string(key)<<" bytes="<<e.source.size()<<" hlsl_bytes="<<hlsl.source.size()<<" translation_ms="<<ms<<'\n';
            if(&e==largest[uint32_t(e.key.type)]) {
                std::cout<<"LARGEST "<<key_string(key)<<" code_bytes="<<validate_container(e.source).code.size()*4<<" budget_ms=50 translation_ms="<<ms<<'\n';
                if(ms>=50)throw std::runtime_error("largest known shader exceeded 50 ms translation budget");
            }
        }
        std::sort(times.begin(),times.end());
        const auto p=[&](double q){return times[size_t(std::ceil(q*times.size()))-1];};
        std::cout<<"translation_count="<<times.size()<<" translation_min_ms="<<times.front()<<" translation_median_ms="<<p(.5)
            <<" translation_p95_ms="<<p(.95)<<" translation_p99_ms="<<p(.99)<<" translation_max_ms="<<times.back()<<'\n';
        return 0;
    }
    const std::string common=old_common();
    std::atomic<size_t> next=0,identical=0,explained=0,unexplained=0;std::mutex mutex;
    auto worker=[&] {
        for(size_t i;(i=next.fetch_add(1))<entries.size();) {
            const auto& e=entries[i];
            try {
                auto current=translate(e.source,{0});
                if(current.dxil==e.dxil) {++identical;continue;}
                auto baseline=translate_hlsl(e.source,{0},false,common);
                if(e.key.type==ShaderType::vertex)old_epilogue(baseline.source);
                auto profile=e.mask ? L"lib_6_3" : e.key.type==ShaderType::vertex ? L"vs_6_0":L"ps_6_0";
                if(baseline.specialization_mask!=e.mask || compile_hlsl(baseline.source,profile,false)!=e.dxil)
                    throw std::runtime_error("old pack bytecode could not be reproduced from the pinned translator and old adapters");
                // The control comparison exactly reproduces the original. The
                // current path removes the old resolution/aspect epilogue and
                // materializes the selected specialization as a stage shader.
                ++explained;
            } catch(const std::exception& error) {++unexplained;std::lock_guard lock(mutex);std::cout<<"UNEXPLAINED "<<key_string(e.key)<<" "<<error.what()<<'\n';}
        }
    };
    std::vector<std::thread> workers;for(unsigned i=1;i<6;++i)workers.emplace_back(worker);worker();for(auto& t:workers)t.join();
    std::cout<<"entries="<<count<<" identical="<<identical<<" differing_but_explained="<<explained<<" unexplained="<<unexplained<<'\n';
    return unexplained?1:0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
