// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "shader_library.h"
#include "shadow_sum.h"
#include <cstdlib>
#include <stdexcept>
#include <string_view>

namespace sfr::shaders {
inline std::string_view shadow_gate_mode() {
    static const std::string_view mode=[]() -> std::string_view {
        const char* value=std::getenv("CORE_SHADOW_GATE_EPS");
        const std::string_view setting=value?value:"on";
        if(setting=="off" || setting=="0")return "off";
        if(setting=="on" || setting=="1")return "on";
        for(const auto* view:{"lit","view_s","view_gate","view_base","view_normal","view_nosample","view_light","view_add"})
            if(setting==view)return view;
        throw std::invalid_argument("CORE_SHADOW_GATE_EPS requires off, on, 0, 1, lit, view_s, view_gate, view_base, view_normal, view_nosample, view_light or view_add");
    }();
    return mode;
}
inline std::filesystem::path shadow_gate_cache_path(std::filesystem::path path) {
    const auto mode=shadow_gate_mode();
    if(!path.empty())path+=mode=="on"?".shadow-gate-eps-v2":".shadow-gate-"+std::string(mode)+"-v2";
    return path;
}
inline bool apply_shadow_gate(std::string& text,const ShaderKey& key,std::string_view mode) {
    if(mode=="off" || key.type!=ShaderType::pixel)return false;
    if(mode=="on" || mode=="lit" || mode=="view_gate") {
        const auto gates=shadow_gates(text);
        if(gates.empty())return false;
        if(gates.size()!=1)throw std::runtime_error("ambiguous shadow gates: "+key_string(key));
        const auto& g=gates.front();
        if(mode=="on")text.replace(g.at,g.size,g.destination+" = (float)((0.999999 > "+g.sum+"));");
        else if(mode=="lit")text.replace(g.at,g.size,g.sum+" = 1.0;\n\t"+g.destination+" = 0.0;");
        else {
            text.insert(g.at+g.size,"\n\tfloat3 sfrShadowView = float3("+g.destination+", "+g.destination+", "+g.destination+");");
            size_t at=0;
            while((at=text.find("return output;",at))!=text.npos) {
                const std::string view="output.oC0.xyz = sfrShadowView; ";
                text.insert(at,view);at+=view.size()+14;
            }
        }
        return true;
    }
    // The remaining material views name registers verified only on the wrist cuff.
    if(key.hash!=0x4853DAAF62D747EDull)return false;
    constexpr std::string_view gate="\tr1.w = (float)((c255.y > r4.z));\n";
    const auto replace=[&](std::string_view from,std::string_view to) {
        const auto at=text.find(from);
        if(at==std::string::npos || text.find(from,at+from.size())!=std::string::npos)
            throw std::runtime_error("shadow gate "+std::string(mode)+" pattern mismatch: "+key_string(key)+" at "+std::string(from));
        text.replace(at,from.size(),to);
    };
    const auto capture=[&](std::string_view after,std::string_view value) {
        replace(after,std::string(after)+"\tfloat3 sfrShadowView = "+std::string(value)+";\n");
    };
    if(mode=="view_nosample") {
        // Decode uses r10.zxy - 0.5, then normalises: this becomes (0,0,1).
        constexpr std::string_view after_normal="\tr9.w = (float)((dot(r1.zxy, r1.zxy)));\n";
        replace(after_normal,"\tr10.xyz = float3(0.5, 1.0, 0.5);\n"+std::string(after_normal));
    } else {
        if(mode=="view_s")replace(gate,"\tfloat3 sfrShadowView = r4.zzz;\n"+std::string(gate));
        // These registers still hold both samples at the first base-alpha calculation in either fetch emitter.
        else if(mode=="view_base")capture("\tps = u_TexBaseAlpha.x * r10.w;\n","r10.zyx");
        else if(mode=="view_normal")capture("\tr5.xyw = (float3)((r5.xyw * r0.yyy));\n","0.5 + 0.5 * r5.xyw");
        else if(mode=="view_light")capture("\tr9.xyz = (float3)((r2.zxy + r9.xzy));\n","r9.xzy");
        else if(mode=="view_add")capture("\tps = u_TexBaseAlpha.x * r10.w;\n","r1.yzw");
        else throw std::invalid_argument("unknown shadow gate view: "+std::string(mode));
        constexpr std::string_view output="\toutput.oC0.xyz = (float3)((r4.xyz * r6.xyz + r7.xyz));\n";
        replace(output,std::string(output)+"\toutput.oC0.xyz = sfrShadowView;\n");
    }
    return true;
}
}
