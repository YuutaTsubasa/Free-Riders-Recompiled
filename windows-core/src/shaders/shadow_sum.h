// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <regex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sfr::shaders {
struct ShadowGate {size_t at,size;std::string destination,one,sum;};
// Recognise the emitted PCF data flow, including register reuse, before changing its strict gate.
// shortcut: only the verified four-tap emitter forms; extend with a real fixture if the emitter changes.
inline std::vector<ShadowGate> shadow_gates(const std::string& text) {
    if(text.find("s_texShadow_Texture2DDescriptorIndex")==text.npos &&
       text.find("s_texStageShadow_Texture2DDescriptorIndex")==text.npos)return {};
    struct Definition {size_t at,end;std::string reg,mask,rhs;};
    std::vector<Definition> defs;
    static const std::regex assignment(R"(\b(r[0-9]+|ps)(?:\.([xyzw]+))? = ([^;]+);)");
    for(std::sregex_iterator i(text.begin(),text.end(),assignment),end;i!=end;++i) {
        const auto& m=*i;defs.push_back({size_t(m.position()),size_t(m.position()+m.length()),m[1],m[2],m[3]});
    }
    const auto previous=[&](const std::string& reg,const std::string& mask,size_t before)->const Definition* {
        for(auto i=defs.rbegin();i!=defs.rend();++i)if(i->at<before && i->reg==reg &&
            (mask.empty() || i->mask.find_first_of(mask)!=std::string::npos))return &*i;
        return nullptr;
    };
    const auto one=[&](const std::string& value) {
        if(value=="1.0")return true;
        if(value.size()!=6 || (value.substr(0,5)!="c255." && value.substr(0,5)!="c254."))return false;
        const auto component=std::string_view("xyzw").find(value.back());if(component==std::string_view::npos)return false;
        const auto prefix="float4 "+value.substr(0,4)+" = asfloat(uint4(";
        auto at=text.find(prefix);if(at==text.npos)return false;at+=prefix.size();
        for(size_t i=0;i<component;++i){at=text.find(", ",at);if(at==text.npos)return false;at+=2;}
        return text.compare(at,10,"0x3F800000")==0;
    };
    const auto split=[](const std::string& value) {const auto dot=value.find('.');return std::pair{value.substr(0,dot),value.substr(dot+1)};};
    const auto pcf=[&](const Definition& dot) {
        static const std::regex sum(R"(\(float\)\(\(dot\((r[0-9]+)\.wzxy, (r[0-9]+)\.wzxy\)\)\))");
        static const std::regex weight(R"(\(float4\)\(\((r[0-9]+)\.([xyzw]{4}) \* \1\.([xyzw]{4})\)\))");
        static const std::regex compare(R"(\(float4\)\(\(r[0-9]+\.([xyzw])\1\1\1 >= (r[0-9]+)\.xyzw\)\))");
        std::smatch s,w,c;
        if(!std::regex_match(dot.rhs,s,sum))return false;
        const auto* weights=previous(s[1],"xyzw",dot.at);const auto* comparisons=previous(s[2],"xyzw",dot.at);
        if(!weights || weights->mask!="xyzw" || !std::regex_match(weights->rhs,w,weight) ||
           !comparisons || comparisons->mask!="xyzw" || !std::regex_match(comparisons->rhs,c,compare))return false;
        const auto pair=w[2].str()+"/"+w[3].str();
        if(pair!="ywyx/wxzz" && pair!="xwxy/wyzz" && pair!="xzxy/zyww" && pair!="xyxz/yzww")return false;
        unsigned offsets=0;std::string sampler;
        for(char lane:std::string_view("xyzw")) {
            const auto* sample=previous(c[2],std::string(1,lane),comparisons->at);
            if(!sample || sample->mask!=std::string(1,lane))return false;
            auto fetch=sample->rhs;
            if(fetch=="sfrSample.x") {
                const auto start=text.rfind("{ float4 sfrSample = ",sample->at);
                if(start==text.npos)return false;
                fetch=text.substr(start,sample->at-start);
            } else if(!fetch.starts_with("tfetch2D(") || !fetch.ends_with(").x"))return false;
            const std::string name=fetch.find("s_texStageShadow_Texture2DDescriptorIndex")!=fetch.npos?"s_texStageShadow":
                fetch.find("s_texShadow_Texture2DDescriptorIndex")!=fetch.npos?"s_texShadow":"";
            if(name.empty() || (!sampler.empty() && sampler!=name))return false;sampler=name;
            unsigned bit=1;
            for(const char* offset:{"float2(-0.5, -0.5)","float2(0.5, -0.5)","float2(-0.5, 0.5)","float2(0.5, 0.5)"}) {
                if(fetch.find(offset)!=fetch.npos)offsets|=bit;bit<<=1;
            }
        }
        return offsets==15;
    };
    const auto is_sum=[&](auto&& self,const std::string& value,size_t before,unsigned depth)->bool {
        if(depth>8)return false;
        const auto [reg,lane]=split(value);const auto* d=previous(reg,lane,before);
        if(!d || d->mask!=lane)return false;
        if(pcf(*d))return true;
        std::smatch m;
        static const std::regex minimum(R"(\(float\)\(\(min\((r[0-9]+\.[xyzw]), (r[0-9]+\.[xyzw])\)\)\))");
        static const std::regex outside(R"(\(float\)\(\(selectWrapper\(r[0-9]+\.[xyzw] == 0.0, (r[0-9]+\.[xyzw]), (c25[45]\.[xyzw])\)\)\))");
        if(std::regex_match(d->rhs,m,minimum))return self(self,m[1],d->at,depth+1) && self(self,m[2],d->at,depth+1);
        if(std::regex_match(d->rhs,m,outside))return one(m[2]) && self(self,m[1],d->at,depth+1);
        if(d->rhs=="ps") {
            const auto* scalar=previous("ps","",d->at);
            static const std::regex full_lit(R"(max\((c25[45]\.[xyzw]), \1\))");
            if(scalar && std::regex_match(scalar->rhs,m,full_lit) && one(m[1]) &&
               text.substr(scalar->end,d->at-scalar->end)=="\n\t\t" &&
               std::string_view(text).substr(0,scalar->at).ends_with("\tif (p0)\n\t{\n\t\t"))
                return self(self,value,scalar->at,depth+1);
        }
        return false;
    };
    static const std::regex gate(R"(\(float\)\(\((c25[45]\.[xyzw]|1\.0) > (r[0-9]+\.[xyzw])\)\))");
    std::vector<ShadowGate> result;
    for(const auto& d:defs) {
        std::smatch m;
        if(d.mask.size()==1 && std::regex_match(d.rhs,m,gate) && one(m[1]) && is_sum(is_sum,m[2],d.at,0))
            result.push_back({d.at,d.end-d.at,d.reg+"."+d.mask,m[1],m[2]});
    }
    return result;
}
}
