// SPDX-License-Identifier: GPL-3.0-or-later
#include "shaders/shadow_gate.h"
#include "shaders/ps_diagnostic.h"
#include <set>
#include <tuple>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>

using namespace sfr::shaders;
void check(bool value,const char* message) {if(!value)throw std::runtime_error(message);}
template<class F> void rejects(F action) {
    bool failed=false;try{action();}catch(const std::exception&){failed=true;}check(failed,"expected rejection");
}
void test_structure(const std::string& original,const ShaderKey& key) {
    const auto gates=shadow_gates(original);check(gates.size()==1,"synthetic two-map rule hit");
    const auto& g=gates.front();
    for(const auto* mode:{"on","lit","view_gate"}) {
        auto text=original;auto any_pixel=key;any_pixel.hash=123;
        check(apply_shadow_gate(text,any_pixel,mode),"rule depends on structure, not hash");
        check(text.find("ps = -abs(r27.y) > 0.0;")!=text.npos,"unrelated comparison intact");
        if(std::string_view(mode)=="view_gate") {
            check(text.find("float3 sfrShadowView = float3(r1.w, r1.w, r1.w);")<text.find("r1.w = 0.25;"),"gate captured before register reuse");
            check(text.find("sfrTargetScale[0]; output.oC0.xyz = sfrShadowView; return output;")!=text.npos,"view at final return");
        }
    }
    for(const auto& [from,to]:{std::pair{"s_texShadow_","s_texBase_"},
                             {"r22.xxxx >= r20.xyzw","r22.xxxx < r20.xyzw"},
                             {"dot(r24.wzxy, r25.wzxy)","dot(r24.xyz, r25.xyz)"},
                             {"r23.xyxz * r23.yzww","r23.xxxx * r23.yyyy"},
                             {"min(r4.z, r27.x)","min(r4.z, r27.y)"},
                             {"float2(0.5, 0.5)","float2(-0.5, 0.5)"},
                             {"0x3F800000","0x3F000000"}}) {
        auto broken=original;size_t at=0;
        check(broken.find(from)!=broken.npos,"synthetic mutation anchor exists");
        while((at=broken.find(from,at))!=broken.npos){broken.replace(at,std::strlen(from),to);at+=std::strlen(to);}
        for(const auto* mode:{"on","lit","view_gate"}) {
            auto text=broken;check(!apply_shadow_gate(text,key,mode) && text==broken,"broken provenance untouched");
        }
    }
    auto overwritten=original;overwritten.insert(g.at,"r4.z = 0.5;\n\t");
    auto text=overwritten;check(!apply_shadow_gate(text,key,"on") && text==overwritten,"sum overwrite invalidates provenance");
    const std::string unrelated="r31.x = 0.5;\nr30.x = (float)((c255.y > r31.x));\n";
    text=original+unrelated;check(apply_shadow_gate(text,key,"on") && text.ends_with(unrelated),"gate-shaped unrelated comparison untouched");
    for(const auto& [name,hash,hit]:{std::tuple{"shadow_single.hlsl",0x1020304050607080ull,true},
                                   {"shadow_plain.hlsl",0x1122334455667788ull,false}}) {
        std::ifstream file(std::filesystem::path(__FILE__).parent_path()/"reference"/name);
        check(bool(file),"open synthetic single-shadow/non-shadow fixture");
        const std::string fixture{std::istreambuf_iterator<char>(file),{}};
        for(const auto* mode:{"on","lit","view_gate"}) {
            text=fixture;check(apply_shadow_gate(text,{hash,ShaderType::pixel,{9}},mode)==hit,"synthetic single-shadow/non-hit");
            if(!hit)check(text==fixture,"synthetic non-shadow shader byte identical");
            else if(std::string_view(mode)=="view_gate")check(text.find("output.oC0.xyz = sfrShadowView; return output;")!=text.npos,"single-map gate view reaches output");
        }
    }
}
void test_ps_id(const std::string& original,const ShaderKey& key) {
    const auto off=parse_ps_diagnostic("","");
    auto text=original;check(!apply_ps_diagnostic(text,key,off) && text==original,"unset ID text identical");
    check(ps_diagnostic_cache_path("live.cache",off)=="live.cache","unset ID path identical");
    for(const auto* bad:{"x","4853DAAF62D747ED,",",4853DAAF62D747ED","4853DAAF62D747EG"})rejects([&]{parse_ps_diagnostic("",bad);});
    rejects([]{parse_ps_diagnostic("invalid","");});
    const auto id=parse_ps_diagnostic("on","");
    const auto highlight=parse_ps_diagnostic("","4853DAAF62D747ED,4e8888bd68d55cd8");
    const auto reordered=parse_ps_diagnostic("","4E8888BD68D55CD8,0x4853daaf62d747ed,4853daaf62d747ed");
    check(ps_diagnostic_cache_path("pso",highlight)==ps_diagnostic_cache_path("pso",reordered),"canonical highlight list");
    check(ps_diagnostic_cache_path({},id).empty(),"empty cache remains disabled");
    check(ps_diagnostic_cache_path("pso",id)!=ps_diagnostic_cache_path("pso",highlight),"ID and highlight isolate caches");
    check(ps_diagnostic_cache_path("pso",id)!=std::filesystem::path("pso"),"ID isolated from off");
    const auto& wrapped=original;
    text=wrapped;check(apply_ps_diagnostic(text,key,id),"ID applied");
    check(text.find("1.0); return output;")!=text.npos,"ID alpha forced to one after target scale");
    check(text.find("clip(")!=text.npos,"original alpha test retained");
    text=wrapped;check(apply_ps_diagnostic(text,key,highlight),"highlight applied");
    check(text.find("float4(0.0/255.0, 255.0/255.0, 0.0/255.0, 1.0)")!=text.npos,"solid green");
    text=wrapped;check(!apply_ps_diagnostic(text,{123,ShaderType::pixel,{9}},highlight) && text==wrapped,"unlisted shader unchanged");
    text=wrapped;check(!apply_ps_diagnostic(text,{key.hash,ShaderType::vertex,{9}},id) && text==wrapped,"vertex unchanged");
}
bool test_corpus(const std::filesystem::path& root) {
    if(!std::filesystem::exists(root)) {
        std::cout<<"SKIP shadow gate private corpus: supplied directory is unavailable\n";
        return false;
    }
    size_t variants=0,hits=0;std::set<std::string> hashes;
    for(const auto& entry:std::filesystem::directory_iterator(root)) {
        if(entry.path().extension()!=".hlsl")continue;
        std::ifstream file(entry.path());const std::string original{std::istreambuf_iterator<char>(file),{}};
        const auto gates=shadow_gates(original);++variants;
        const ShaderKey key{std::stoull(entry.path().filename().string().substr(0,16),nullptr,16),ShaderType::pixel,{9}};
        if(!gates.empty()){++hits;hashes.insert(entry.path().filename().string().substr(0,16));}
        for(const auto* mode:{"off","on","lit","view_gate"}) {
            auto text=original;
            const bool enabled=std::string_view(mode)!="off" && !gates.empty();
            check(apply_shadow_gate(text,key,mode)==enabled,"corpus hit/non-hit");
            if(!enabled){check(text==original,"corpus non-hit/off byte identical");continue;}
            check(gates.size()==1,"one verified gate per shader");
            if(std::string_view(mode)=="view_gate")continue;
            const auto& g=gates.front();auto expected=original;
            const auto replacement=std::string_view(mode)=="on"?g.destination+" = (float)((0.999999 > "+g.sum+"));":g.sum+" = 1.0;\n\t"+g.destination+" = 0.0;";
            expected.replace(g.at,g.size,replacement);check(text==expected,"only verified gate changed in real text");
        }
    }
    check(variants==1736 && hits==168 && hashes.size()==21,"full indexed pixel corpus coverage");
    std::cout<<"corpus variants="<<variants<<" hits="<<hits<<" hashes="<<hashes.size()<<'\n';
    return true;
}
int main(int argc,char** argv) try {
    const std::string_view setting=argc>1?argv[1]:"unset";
    check(!_putenv_s("CORE_SHADOW_GATE_EPS",setting=="unset"?"":setting.data()),"set environment");
    if(setting=="invalid") {rejects([]{shadow_gate_mode();});return 0;}
    const auto mode=setting=="0"?"off":setting=="unset" || setting=="1"?"on":setting;
    check(shadow_gate_mode()==mode,"setting");
    check(!_putenv_s("CORE_SHADOW_GATE_EPS",mode=="off"?"on":"off"),"change environment");
    check(shadow_gate_mode()==mode,"setting must be parsed once");
    check(shadow_gate_cache_path({}).empty(),"disabled cache stays disabled");
    const std::string suffix=mode=="on"?".shadow-gate-eps-v2":".shadow-gate-"+std::string(mode)+"-v2";
    for(const auto* path:{"shader-cache/live.cache","pipeline-cache/live.psolib"})
        check(shadow_gate_cache_path(path)==std::filesystem::path(std::string(path)+suffix),"cache isolation");

    const ShaderKey key{0x4853DAAF62D747EDull,ShaderType::pixel,{9}};
    const auto fixture=std::filesystem::path(__FILE__).parent_path()/"reference/shadow_cuff.hlsl";
    std::ifstream file(fixture);check(bool(file),"open synthetic two-map shader");
    std::string original{std::istreambuf_iterator<char>(file),{}};
    const std::string gate="\tr1.w = (float)((c255.y > r4.z));\n";
    const std::string output="\toutput.oC0.xyz = (float3)((r4.xyz * r6.xyz + r7.xyz));\n";
    struct Edit {const char* mode;std::string from,to;bool view;};
    const Edit edits[]={
        {"off","","",false},
        {"on",gate,"\tr1.w = (float)((0.999999 > r4.z));\n",false},
        {"lit",gate,"\tr4.z = 1.0;\n\tr1.w = 0.0;\n",false},
        {"view_s",gate,"\tfloat3 sfrShadowView = r4.zzz;\n"+gate,true},
        {"view_base","\tps = u_TexBaseAlpha.x * r10.w;\n","\tps = u_TexBaseAlpha.x * r10.w;\n\tfloat3 sfrShadowView = r10.zyx;\n",true},
        {"view_normal","\tr5.xyw = (float3)((r5.xyw * r0.yyy));\n",
            "\tr5.xyw = (float3)((r5.xyw * r0.yyy));\n\tfloat3 sfrShadowView = 0.5 + 0.5 * r5.xyw;\n",true},
        {"view_nosample","\tr9.w = (float)((dot(r1.zxy, r1.zxy)));\n",
            "\tr10.xyz = float3(0.5, 1.0, 0.5);\n\tr9.w = (float)((dot(r1.zxy, r1.zxy)));\n",false},
        {"view_light","\tr9.xyz = (float3)((r2.zxy + r9.xzy));\n",
            "\tr9.xyz = (float3)((r2.zxy + r9.xzy));\n\tfloat3 sfrShadowView = r9.xzy;\n",true},
        {"view_add","\tps = u_TexBaseAlpha.x * r10.w;\n","\tps = u_TexBaseAlpha.x * r10.w;\n\tfloat3 sfrShadowView = r1.yzw;\n",true}
    };
    for(const auto& edit:edits) {
        const bool enabled=std::string_view(edit.mode)!="off";
        auto expected=original;
        if(enabled) {
            const auto at=expected.find(edit.from);check(at!=expected.npos,"fixture capture point");
            expected.replace(at,edit.from.size(),edit.to);
        }
        if(edit.view) {
            const auto at=expected.find(output);check(at!=expected.npos,"fixture final output");
            expected.insert(at+output.size(),"\toutput.oC0.xyz = sfrShadowView;\n");
        }
        for(const auto bits:{0u,1u,9u,13u}) {
            auto variant=key;variant.options.bits=bits;auto text=original;
            check(apply_shadow_gate(text,variant,edit.mode)==enabled,"mode rewrite");
            check(text==expected,"only the specified capture/substitution and RGB output may change");
            check(variant.hash==key.hash && variant.options.bits==bits,"keys unchanged");
        }
        for(const auto other:{ShaderKey{key.hash,ShaderType::vertex,{9}}}) {
            auto text=original;check(!apply_shadow_gate(text,other,edit.mode) && text==original,"unrelated shader");
        }
        if(!enabled)continue;
        auto missing=std::string("other < 1.0;\n"),duplicate=original+original;
        if(std::string_view(edit.mode)=="on" || std::string_view(edit.mode)=="lit")check(!apply_shadow_gate(missing,key,edit.mode),"missing structure untouched");
        else rejects([&]{apply_shadow_gate(missing,key,edit.mode);});
        rejects([&]{apply_shadow_gate(duplicate,key,edit.mode);});
        if(edit.view) {
            missing=original;missing.erase(missing.find(output),output.size());
            rejects([&]{apply_shadow_gate(missing,key,edit.mode);});
            duplicate=original+output;
            rejects([&]{apply_shadow_gate(duplicate,key,edit.mode);});
        }
    }
    auto missing=std::string("other < 1.0;\n");
    check(!apply_shadow_gate(missing,key,"off") && missing=="other < 1.0;\n","off is byte-identical without patterns");
    const float flat[]={0.5f,1.0f,0.5f};
    const float decoded[]={flat[2]-0.5f,flat[0]-0.5f,flat[1]-0.5f};
    const auto length=std::sqrt(decoded[0]*decoded[0]+decoded[1]*decoded[1]+decoded[2]*decoded[2]);
    check(decoded[0]/length==0 && decoded[1]/length==0 && decoded[2]/length==1,"flat input decodes to +Z");
    check(std::nextafter(1.0f,0.0f)<1.0f && !(std::nextafter(1.0f,0.0f)<0.999999f),"one ULP below one");
    check(0.99f<0.999999f && !(1.0f<0.999999f),"shadowed and fully lit cases");
    test_structure(original,key);
    test_ps_id(original,key);
    if(argc>2) {if(!test_corpus(argv[2]))return 77;}
    else std::cout<<"SKIP shadow gate private corpus: no directory supplied\n";
    std::cout<<"shadow gate "<<setting<<" passed\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
