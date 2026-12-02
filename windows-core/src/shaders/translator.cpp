// SPDX-License-Identifier: GPL-3.0-or-later
#include "vendor_pch.h"
#include "vendor/shader_recompiler.h"
#include "shader_library.h"
#include "container.h"
#include "dxc.h"
#include "text_replace.h"
#include "shadow_gate.h"
#include "ps_diagnostic.h"
#include "shader_text.h"
#include "legacy/shader_inputs.h"
#include "legacy/vertex_palette.h"
#include "legacy/loop_constants.h"
#include <chrono>
#include <array>
#include <charconv>
#include <set>

namespace sfr::shaders {
namespace {
struct FetchContext { bool raw, has_1d_fetch,live; std::vector<VertexFetch> fetches; };
thread_local FetchContext* active = nullptr;
template<class T> T instruction(const Container& c, uint32_t address) {
    T result; static_assert(sizeof(T)==12); std::memcpy(&result,c.code.data()+address*3,12); return result;
}
std::vector<VertexFetch> fetches(const Container& c) {
    std::vector<VertexFetch> result;
    VertexFetch inherited{};
    bool have_full=false;
    for(auto [address,is_fetch]:c.instructions) {
        if(!is_fetch || (c.code[address*3]&31)!=0)continue;
        auto f=instruction<VertexFetchInstruction>(c,address);
        if(!f.isMiniFetch) {
            if(f.srcRegisterAm || f.dstRegisterAam || f.srcRegister>=32 || f.dstRegister>=32)
                throw std::invalid_argument("relative/out-of-range vertex fetch register");
            inherited={address,uint32_t(f.constIndex)*3u+f.constIndexSelect,f.srcRegister,f.srcSwizzle,
                f.stride,f.format,f.formatCompAll,f.numFormatAll,f.offset,f.expAdjust,f.isIndexRounded};
            have_full=true;
        }
        if(!have_full)throw std::invalid_argument("mini fetch has no preceding full fetch");
        auto value=inherited; value.instruction=address; value.offset_words=f.offset;
        auto prior=std::find_if(result.begin(),result.end(),[&](auto& item){return item.instruction==address;});
        if(prior==result.end())result.push_back(value);
        else if(std::memcmp(&*prior,&value,sizeof(value)))throw std::invalid_argument("context-dependent mini fetch");
    }
    if(result.size()>256)throw std::invalid_argument("more than 256 vertex fetch descriptors");
    return result;
}
void add_range(std::vector<ConstantRange>& ranges, const std::set<uint32_t>& used) {
    for(uint32_t i:used) {
        if(!ranges.empty() && ranges.back().first+ranges.back().count==i)++ranges.back().count;
        else ranges.push_back({i,1});
    }
}
struct Uses {std::set<uint32_t> absolute;bool relative=false;};
auto identifier_uses(std::string_view code) {
    std::unordered_map<std::string_view,Uses> uses;
    struct Access {Uses* uses;uint32_t index;size_t digits_end;};
    std::vector<Access> pending;
    const auto word=[](char c){return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='_';};
    size_t last_non_space=0;
    for(size_t at=0;at<code.size();) {
        if(word(code[at])) {
            size_t end=at+1;while(end<code.size() && word(code[end]))++end;
            auto& use=uses[code.substr(at,end-at)];
            if(end+1<code.size() && code[end]=='(' && code[end+1]>='0' && code[end+1]<='9') {
                size_t digits=end+1;while(digits<code.size() && code[digits]>='0' && code[digits]<='9')++digits;
                uint32_t index=0;auto result=std::from_chars(code.data()+end+1,code.data()+digits,index);
                if(result.ec==std::errc{})pending.push_back({&use,index,digits});
            }
            last_non_space=end-1;at=end;
        } else {
            // Each call ends at the first ')' just as the emitted macro-access pattern did.
            if(code[at]==')') {
                for(auto access:pending) {
                    if(last_non_space<access.digits_end)access.uses->absolute.insert(access.index);
                    else access.uses->relative=true;
                }
                pending.clear();
            }
            if(code[at]!=' ' && code[at]!='\t')last_non_space=at;
            ++at;
        }
    }
    return uses;
}
Reflection reflect(const Container& c,std::span<const uint8_t> data,const std::string& text,const std::vector<VertexFetch>& vertex) {
    Reflection r; r.vertex_fetches=vertex;
    size_t main=text.find(" shaderMain("), body=text.find("\n{",main);
    if(body==std::string::npos)throw std::runtime_error("translator emitted no shader body");
    std::string_view code(text.data()+body,text.size()-body);
    const auto uses=identifier_uses(code);
    std::set<uint32_t> floats,ints,bools,textures,samplers;
    const auto word=[&](size_t at){return be32(data,at);};
    size_t cb=c.constants+4,ci=cb+word(cb+16);
    for(uint32_t i=0;i<word(cb+12);++i) {
        size_t at=ci+20*i;
        std::string name(reinterpret_cast<const char*>(data.data()+cb+word(at)));
        uint32_t meta=word(at+4),set=meta>>16,reg=meta&65535,count=word(at+8)>>16;
        const auto found=uses.find(name);
        if(found==uses.end())continue;
        if(set==2) {
            if(count==1)floats.insert(reg);
            else {
                for(auto index:found->second.absolute)floats.insert(reg+index);
                if(found->second.relative)for(uint32_t j=reg;j<reg+count;++j)floats.insert(j);
            }
        } else if(set==0)bools.insert(reg);
    }
    for(auto [address,is_fetch]:c.instructions) {
        if(is_fetch) {
            auto f=instruction<TextureFetchInstruction>(c,address);
            if(f.opcode==FetchOpcode::TextureFetch || f.opcode==FetchOpcode::GetTextureWeights) {
                textures.insert(f.constIndex);samplers.insert(f.constIndex);
            }
        }
    }
    // Loop constants embedded in the program are local definitions, not uploads.
    for(uint32_t i=0;i<32;++i) {
        const std::string name="i"+std::to_string(i);
        if(uses.contains(name) &&
           code.find("int4 "+name+" = int4(")==std::string::npos)ints.insert(i);
    }
    add_range(r.floats,floats);add_range(r.integers,ints);add_range(r.booleans,bools);
    r.textures.assign(textures.begin(),textures.end());r.samplers.assign(samplers.begin(),samplers.end());
    uint32_t count=(word(c.shader+20)>>5)&31;
    size_t at=c.shader+(c.type==ShaderType::vertex ? 36+4*(word(c.shader+24)+word(c.shader+28)) : 32);
    for(uint32_t i=0;i<count;++i) {uint32_t v=word(at+4*i);r.interpolators.push_back({i,(v>>4)&15,v&15,(v>>8)&15});}
    return r;
}
std::vector<uint8_t> prepare(std::span<const uint8_t> source,const Container& c,bool raw) {
    std::vector<uint8_t> data(source.begin(),source.end());
    if(c.type==ShaderType::pixel)return data;
    uint32_t count=be32(data,c.shader+28),skip=be32(data,c.shader+24);
    static constexpr uint32_t usages[][2]={{0,1},{0,2},{0,3},{3,1},{3,2},{3,3},{6,1},{6,2},{6,3}};
    for(uint32_t i=0;i<count;++i) {
        size_t at=c.shader+36+4*(skip+i);uint32_t v=be32(data,at),usage=(v>>12)&15,index=(v>>16)&15;
        if(raw) {usage=0;index=0;}
        else if(usage==5 && index>=4 && index<=12) {usage=usages[index-4][0];index=usages[((v>>16)&15)-4][1];}
        store_be32(data,at,(v&~0xff000u)|(usage<<12)|(index<<16));
    }
    return data;
}
}
std::vector<PlannedVertexFetch> reflect_vertex_fetches(std::span<const uint8_t> bytes,bool narrow2) {
    const auto c=validate_container(bytes);bool untouched=true;
    for(auto [address,is_fetch]:c.instructions) {
        if(!is_fetch) {
            const auto a=instruction<AluInstruction>(c,address);
            if(!a.exportData && (((a.vectorDest==0 || a.vectorDestRelative) && (a.vectorWriteMask&1)) ||
                ((a.scalarDest==0 || a.scalarDestRelative) && (a.scalarWriteMask&1))))untouched=false;
        } else {
            // Vertex and texture fetch destinations share these bits; unknown opcodes fail closed.
            const auto f=instruction<VertexFetchInstruction>(c,address);
            if(f.dstRegisterAam || (f.dstRegister==0 && (f.dstSwizzle&7)!=7))untouched=false;
            if(f.opcode!=FetchOpcode::VertexFetch && f.opcode!=FetchOpcode::TextureFetch)untouched=false;
        }
    }
    std::vector<PlannedVertexFetch> result;
    for(auto f:fetches(c))result.push_back({f,untouched && f.source_register==0 && f.source_component==0});
    if(!narrow2 || c.type!=ShaderType::vertex)return result;
    for(uint32_t i=0;i<be32(bytes,c.shader+28);++i) {
        const auto v=be32(bytes,c.shader+36+4*(be32(bytes,c.shader+24)+i));
        for(auto& f:result)if(f.instruction==(v&4095)){f.usage=(v>>12)&15;f.usage_index=(v>>16)&15;}
    }
    // A component is an index only if every incoming path preserves the entry vertex ID.
    for(auto cf:c.control_flow) {
        const auto op=(cf>>44)&15;
        if(op==9 || op==10)return result;
        if((op==7 || op==8 || op==11) && (cf&8191)>=c.control_flow.size())return result;
    }
    enum Value:uint8_t {unknown,vertex,zero,one,half,half_vertex,divisor,reciprocal,fractional_vertex};
    using Index=std::array<std::array<Value,4>,32>;
    std::array<std::array<Value,4>,256> constants{};std::array<bool,256> external{},defined{};
    const auto cb=c.constants+4,ci=cb+be32(bytes,cb+16);
    for(uint32_t i=0;i<be32(bytes,cb+12);++i) {
        const auto meta=be32(bytes,ci+20*i+4),count=be32(bytes,ci+20*i+8)>>16;
        if((meta>>16)==2)for(uint32_t reg=meta&65535;reg<(meta&65535)+count;++reg)external[reg]=true;
    }
    if(c.definitions)for(size_t at=c.definitions+20;be32(bytes,at);at+=8) {
        const auto head=be32(bytes,at),reg=head>>16,count=((head&65535)+3)/4;
        for(uint32_t i=0;i<count && reg+i<256;++i){defined[reg+i]=true;if(!external[reg+i])for(unsigned component=0;component<4;++component) {
            const auto bits=be32(bytes,c.virtual_size+be32(bytes,at+4)+16*i+4*component);
            constants[reg+i][component]=(bits&0x7FFFFFFF)==0?zero:bits==0x3F800000?one:bits==0x3F000000?half:unknown;
        }}
    }
    uint32_t unit=UINT32_MAX;
    // shortcut: consider the first reciprocal uniform; add candidates if remaining spike shaders need another.
    for(auto [address,is_fetch]:c.instructions)if(!is_fetch) {
        const auto a=instruction<AluInstruction>(c,address);const auto component=((a.src3Swizzle>>6)+3)&3;
        if(a.scalarWriteMask && a.scalarOpcode>=AluScalarOpcode::Rcpc && a.scalarOpcode<=AluScalarOpcode::Rcp &&
            !a.src3Select && !a.src3Negate && !a.absConstants && !a.const0Relative && !a.const1Relative && external[a.src3Register] && !defined[a.src3Register]) {
            unit=a.src3Register*4+component;break;
        }
    }
    std::map<uint32_t,size_t> visits;
    for(auto [address,is_fetch]:c.instructions)if(is_fetch)++visits[address];
    const auto prove=[&](uint32_t unit_constant) {
        std::map<uint32_t,size_t> proven;
        const auto sum=[](Value a,Value b){return a==zero?b:b==zero?a:((a==vertex && b==half) || (a==half && b==vertex))?half_vertex:(a==half && b==half)?one:unknown;};
        const auto product=[](Value a,Value b){return a==one?b:b==one?a:(a!=unknown && b!=unknown && (a==zero || b==zero))?zero:
            (((a==vertex || a==half_vertex) && b==reciprocal) || ((b==vertex || b==half_vertex) && a==reciprocal))?fractional_vertex:unknown;};
        const auto extrema=[](Value a,Value b,bool largest){return a==b?a:((a==vertex && b==zero) || (a==zero && b==vertex))?(largest?vertex:zero):unknown;};
        const auto integral=[](Value a){return a==half_vertex?vertex:(a==half || a==fractional_vertex)?zero:(a==vertex || a==zero || a==one)?a:unknown;};
        const auto fractional=[](Value a){return (a==half || a==half_vertex)?half:(a==vertex || a==zero || a==one)?zero:a==fractional_vertex?a:unknown;};
        const auto execute=[&](uint64_t cf,Index index,bool collect) {
            for(uint32_t i=0,seq=uint32_t(cf>>16);i<((cf>>12)&7);++i,seq>>=2) {
                const auto address=uint32_t(cf&4095)+i;
                if(seq&1) {
                    const auto f=instruction<VertexFetchInstruction>(c,address);
                    const auto found=std::find_if(result.begin(),result.end(),[&](const auto& v){return v.instruction==address;});
                    if(collect && found!=result.end() && index[found->source_register][found->source_component]==vertex)++proven[address];
                    if((f.opcode!=FetchOpcode::VertexFetch && f.opcode!=FetchOpcode::TextureFetch) || f.dstRegisterAam || f.dstRegister>=32){index={};continue;}
                    for(unsigned component=0;component<4;++component) {
                        const auto swizzle=(f.dstSwizzle>>(3*component))&7;if(swizzle==7)continue;
                        auto value=swizzle==4?zero:swizzle==5?one:unknown;
                        if(f.isPredicated && value!=index[f.dstRegister][component])value=unknown;
                        index[f.dstRegister][component]=value;
                    }
                } else {
                    const auto a=instruction<AluInstruction>(c,address);if(a.exportData)continue;
                    if(a.vectorDestRelative || a.scalarDestRelative){index={};continue;}
                    const auto before=index;
                    const auto source=[&](uint32_t reg,uint32_t swizzle,bool select,bool negate,unsigned component) {
                        component=((swizzle>>(2*component))+component)&3;Value value=unknown;
                        if(select){if((reg&63)<32)value=before[reg&63][component];}
                        else if(!a.const0Relative && !a.const1Relative) {
                            value=constants[reg][component];if(reg*4+component==unit_constant)value=divisor;
                        }
                        if(negate && value!=zero)value=unknown;return value;
                    };
                    const auto assign=[&](uint32_t reg,unsigned component,Value value,bool saturated) {
                        if(saturated && (value==vertex || value==half_vertex || value==divisor))value=unknown;
                        if(a.isPredicated && value!=before[reg][component])value=unknown;
                        index[reg][component]=value;
                    };
                    if(a.vectorDest<32)for(unsigned component=0;component<4;++component)if(a.vectorWriteMask&(1u<<component)) {
                        const auto first=source(a.src1Register,a.src1Swizzle,a.src1Select,a.src1Negate,component);
                        const auto second=source(a.src2Register,a.src2Swizzle,a.src2Select,a.src2Negate,component);
                        const auto third=source(a.src3Register,a.src3Swizzle,a.src3Select,a.src3Negate,component);
                        Value value=unknown;
                        switch(a.vectorOpcode) {
                        case AluVectorOpcode::Add:value=sum(first,second);break;
                        case AluVectorOpcode::Mul:value=product(first,second);break;
                        case AluVectorOpcode::Mad:value=sum(product(first,second),third);break;
                        case AluVectorOpcode::Max:case AluVectorOpcode::Min:value=extrema(first,second,a.vectorOpcode==AluVectorOpcode::Max);break;
                        case AluVectorOpcode::Floor:case AluVectorOpcode::Trunc:value=integral(first);break;
                        case AluVectorOpcode::Frc:value=fractional(first);break;
                        default:break;
                        }
                        assign(a.vectorDest,component,value,a.vectorSaturate);
                    }
                    if(a.scalarDest<32)for(unsigned component=0;component<4;++component)if(a.scalarWriteMask&(1u<<component)) {
                        const auto first=source(a.src3Register,a.src3Swizzle,a.src3Select,a.src3Negate,3);
                        const auto second=source(a.src3Register,a.src3Swizzle,a.src3Select,a.src3Negate,0);Value value=unknown;
                        switch(a.scalarOpcode) {
                        case AluScalarOpcode::Adds:value=sum(first,second);break;
                        case AluScalarOpcode::Muls:value=product(first,second);break;
                        case AluScalarOpcode::Subs:value=second==zero?first:(first!=unknown && first!=fractional_vertex && first!=reciprocal && first==second)?zero:unknown;break;
                        case AluScalarOpcode::Maxs:case AluScalarOpcode::Mins:value=extrema(first,second,a.scalarOpcode==AluScalarOpcode::Maxs);break;
                        case AluScalarOpcode::Floors:case AluScalarOpcode::Truncs:value=integral(first);break;
                        case AluScalarOpcode::Frcs:value=fractional(first);break;
                        case AluScalarOpcode::Rcpc:case AluScalarOpcode::Rcpf:case AluScalarOpcode::Rcp:value=first==divisor?reciprocal:unknown;break;
                        default:break;
                        }
                        assign(a.scalarDest,component,value,a.scalarSaturate);
                    }
                }
            }
            return index;
        };
        const auto intersect=[](Index& a,const Index& b) {
            bool changed=false;
            for(size_t reg=0;reg<a.size();++reg)for(unsigned component=0;component<4;++component)
                if(a[reg][component]!=unknown && a[reg][component]!=b[reg][component]){a[reg][component]=unknown;changed=true;}
            return changed;
        };
        const auto is_exec=[](uint32_t op){return op==1 || op==2 || op==3 || op==4 || op==5 || op==6 || op==13 || op==14;};
        std::vector<Index> states(c.control_flow.size());std::vector<bool> reached(states.size());
        for(auto& reg:states[0])reg.fill(zero);states[0][0][0]=vertex;reached[0]=true;std::vector<size_t> work{0};
        for(size_t cursor=0;cursor<work.size();++cursor) {
            const auto clause=work[cursor],cf=c.control_flow[clause];const auto op=uint32_t(cf>>44)&15;auto output=states[clause];
            if(is_exec(op)) {
                output=execute(cf,output,false);
                if(op==3 || op==5 || op==13)intersect(output,states[clause]);
                if(op==4 || op==6 || op==14)output=states[clause];
            }
            const auto edge=[&](size_t next) {
                if(next>=states.size())return;
                if(!reached[next]){states[next]=output;reached[next]=true;work.push_back(next);}
                else if(intersect(states[next],output))work.push_back(next);
            };
            if(op!=2)edge(clause+1);
            if(op==7 || op==8 || op==11)edge(size_t(cf&8191));
        }
        for(size_t clause=0;clause<states.size();++clause)if(reached[clause] && is_exec(uint32_t(c.control_flow[clause]>>44)&15))execute(c.control_flow[clause],states[clause],true);
        return proven;
    };
    const auto plain=prove(UINT32_MAX);const auto conditional=unit==UINT32_MAX?plain:prove(unit);
    for(auto& f:result) {
        const auto eligible=[&](const auto& proof){const auto at=proof.find(f.instruction);return at!=proof.end() && at->second==visits[f.instruction];};
        // index+0.5 is exact below 2^23; larger draws keep the original full-range path.
        if(!f.plain_index && eligible(plain)){f.plain_index=true;f.index_limit=0x7FFFFF;}
        else if(!f.plain_index && eligible(conditional)){f.plain_index=true;f.divisor_constant=unit;f.index_limit=0x7FFFFF;}
    }
    return result;
}
bool emit_raw_fetch(ShaderRecompiler& out,const VertexFetchInstruction& f,uint32_t address) {
    if(!active || !active->raw)return false;
    auto it=std::find_if(active->fetches.begin(),active->fetches.end(),[&](auto& v){return v.instruction==address;});
    if(it==active->fetches.end())throw std::runtime_error("missing raw fetch descriptor");
    if(f.isPredicated)out.println("if ({}p0) {{",f.predicateCondition ? "" : "!");
    const uint32_t index=uint32_t(it-active->fetches.begin());
    std::string source=fmt::format("r{}.{}",it->source_register,"xyzw"[it->source_component]);
    if(it->rounded_index)source="floor("+source+" + 0.5)";
    out.println("{{ float4 sfrFetched = sfrFetch({}, {}, {}u);",index,source,it->format);
    for(uint32_t i=0;i<4;++i) {
        uint32_t swizzle=(f.dstSwizzle>>(3*i))&7;
        if(swizzle<4)out.println("r{}.{} = sfrFetched.{};",f.dstRegister,"xyzw"[i],"xyzw"[swizzle]);
        else if(swizzle==4 || swizzle==5)out.println("r{}.{} = {}.0;",f.dstRegister,"xyzw"[i],swizzle-4);
        else if(swizzle==6)throw std::invalid_argument("reserved vertex fetch swizzle");
    }
    out.out+="}\n";if(f.isPredicated)out.out+="}\n";
    return true;
}
bool emit_texture_fetch(ShaderRecompiler& out,const TextureFetchInstruction& f) {
    bool one_dimensional=f.opcode==FetchOpcode::TextureFetch && f.dimension==TextureDimension::Texture1D;
    const bool live_2d=active && active->live && f.dimension==TextureDimension::Texture2D &&
        (f.opcode==FetchOpcode::TextureFetch || f.opcode==FetchOpcode::GetTextureWeights);
    // A 1D program's companion 2D fetches must preserve explicit LOD and coordinates too.
    if(!live_2d && out.isPixelShader && (!active || !active->has_1d_fetch ||
       (f.opcode!=FetchOpcode::SetTextureLod && f.useCompLod)))return false;
    if(f.opcode!=FetchOpcode::SetTextureLod &&
       ((f.opcode!=FetchOpcode::TextureFetch && !live_2d) || (!out.isPixelShader && f.constIndex<16)))return false;
    if(f.srcRegisterAm || f.srcRegister>=32)throw std::invalid_argument("relative/out-of-range texture source");
    if(f.isPredicated)out.println("if ({}p0) {{",f.predCondition ? "" : "!");
    if(f.opcode==FetchOpcode::SetTextureLod) {
        out.println("sfrTextureLod = r{}.{};",f.srcRegister,"xyzw"[f.srcSwizzle&3]);
    } else {
        // shortcut: corpus 1D/vertex fetches use explicit LOD; reject other modes until implemented.
        // Weight queries compute fractions without sampling, so their filter fields are irrelevant.
        if(f.dstRegisterAm || f.dstRegister>=32 || (!one_dimensional && f.dimension!=TextureDimension::Texture2D) ||
           (f.useCompLod && !live_2d) || f.useRegGradients || f.lodBias ||
           (one_dimensional && f.offsetY) || f.offsetZ ||
           (f.opcode==FetchOpcode::TextureFetch && (f.magFilter!=3 || f.minFilter!=3 || f.mipFilter!=3 || f.anisoFilter!=7)))
            throw std::invalid_argument("unsupported explicit texture fetch mode");
        auto sampler=out.samplers.find(f.constIndex-(out.isPixelShader ? 0:16));
        if(sampler==out.samplers.end())throw std::invalid_argument("texture slot has no CTAB sampler");
        std::string coordinate=fmt::format("float2(r{0}.{1}, r{0}.{2})",f.srcRegister,"xyzw"[f.srcSwizzle&3],"xyzw"[(f.srcSwizzle>>2)&3]);
        const auto info=fmt::format("sfrTextureInfo({})",sampler->first);
        if(one_dimensional) {
            if(active && active->live)out.println("{{ float sfrWidth = {}.x;",info);
            else out.println("{{ float sfrWidth = getTexture2DDimensions(g_Texture2DDescriptorHeap[{}_Texture2DDescriptorIndex]).x;",sampler->second);
            coordinate=fmt::format("float2((r{}.{}){} + {} / sfrWidth, 0.5)",f.srcRegister,"xyzw"[f.srcSwizzle&3],
                f.texCoordDenorm ? " / sfrWidth" : "",f.offsetX*0.5f);
        } else if(f.texCoordDenorm || f.offsetX || f.offsetY) {
            if(active && active->live)out.println("{{ float2 sfrTextureSize = {}.xy;",info);
            else out.println("{{ float2 sfrTextureSize = getTexture2DDimensions(g_Texture2DDescriptorHeap[{}_Texture2DDescriptorIndex]);",sampler->second);
            coordinate=f.texCoordDenorm ? fmt::format("({} + float2({}, {})) / sfrTextureSize",coordinate,f.offsetX*0.5f,f.offsetY*0.5f) :
                fmt::format("({} + float2({}, {}) / sfrTextureSize)",coordinate,f.offsetX*0.5f,f.offsetY*0.5f);
        }
        if(f.opcode==FetchOpcode::GetTextureWeights)out.println("{{ float4 sfrSample = float4(frac(({}) * {}.xy - 0.5),0,0);",coordinate,info);
        else if(live_2d && f.useCompLod && out.isPixelShader)out.println("{{ float4 sfrSample = g_Texture2DDescriptorHeap[{0}_Texture2DDescriptorIndex].Sample(g_SamplerDescriptorHeap[{0}_SamplerDescriptorIndex], {1});",sampler->second,coordinate);
        else out.println("{{ float4 sfrSample = g_Texture2DDescriptorHeap[{0}_Texture2DDescriptorIndex].SampleLevel("
            "g_SamplerDescriptorHeap[{0}_SamplerDescriptorIndex], {1}, {2});",sampler->second,coordinate,f.useRegLod ? "sfrTextureLod" : "0.0");
        if(active && active->live && f.opcode!=FetchOpcode::GetTextureWeights)
            out.println("sfrSample *= select((((uint({0}.w).xxxx >> uint4(0,3,6,9)) & 7u) < 4u), {0}.zzzz, float4(1,1,1,1));",info);
        for(uint32_t i=0;i<4;++i) {
            uint32_t swizzle=(f.dstSwizzle>>(3*i))&7;
            if(swizzle<4)out.println("r{}.{} = sfrSample.{};",f.dstRegister,"xyzw"[i],"xyzw"[swizzle]);
            else if(swizzle==4 || swizzle==5)out.println("r{}.{} = {}.0;",f.dstRegister,"xyzw"[i],swizzle-4);
            else if(swizzle==6)throw std::invalid_argument("reserved texture fetch swizzle");
        }
        out.out+="}\n";
        if(one_dimensional || f.texCoordDenorm || f.offsetX || f.offsetY)out.out+="}\n";
    }
    if(f.isPredicated)out.out+="}\n";
    return true;
}
HlslShader translate_hlsl(std::span<const uint8_t> bytes,TranslationOptions options,bool specialize,std::string_view common_override) {
    const auto c=validate_container(bytes);
    if(c.type==ShaderType::pixel) {
        uint32_t outputs=be32(bytes,c.shader+28);
        bool kills=false;
        for(auto [address,is_fetch]:c.instructions)if(!is_fetch) {
            auto a=instruction<AluInstruction>(c,address);
            kills |= (a.vectorOpcode>=AluVectorOpcode::KillEq && a.vectorOpcode<=AluVectorOpcode::KillNe) ||
                     (a.scalarOpcode>=AluScalarOpcode::KillsEq && a.scalarOpcode<=AluScalarOpcode::KillsOne);
        }
        // Container bit 5 accompanies kill instructions; it does not declare an output register.
        if((outputs&~63u) || ((outputs&32u) && !kills))throw std::invalid_argument("unsupported pixel output mask");
    }
    for(uint64_t cf:c.control_flow)if(((cf>>44)&15)==9 || ((cf>>44)&15)==10)
        throw std::invalid_argument("translator does not implement call/return control flow");
    if(c.type==ShaderType::pixel && std::any_of(c.control_flow.begin(),c.control_flow.end(),[](uint64_t cf){return ((cf>>44)&15)==7;})) {
        // shortcut: pixel repeats and unstructured loops need an aL stack/state-machine adapter.
        for(uint64_t cf:c.control_flow)if((((cf>>44)&15)==7 && ((cf>>13)&1)) ||
            (((cf>>44)&15)==11 && (((cf>>13)&1) || ((cf>>33)&1))))
            throw std::invalid_argument("unsupported pixel loop control flow");
    }
    bool has_1d_fetch=false;
    for(auto [address,is_fetch]:c.instructions)if(is_fetch) {
        auto f=instruction<TextureFetchInstruction>(c,address);
        has_1d_fetch |= f.opcode==FetchOpcode::TextureFetch && f.dimension==TextureDimension::Texture1D;
    }
    FetchContext context{options.raw_fetch(),has_1d_fetch,options.live_viewport(),fetches(c)};
    auto data=prepare(bytes,c,options.raw_fetch());
    auto palette=options.raw_fetch() ? std::optional<sfr::VertexPalette>{} : sfr::vertex_palette(data);
    if(palette)data=palette->container;
    ShaderRecompiler recompiler;
    active=&context;
    try { recompiler.recompile(data.data(),common_override.empty()?std::string_view(common_hlsl):common_override); } catch(...) {active=nullptr;throw;}
    active=nullptr;
    std::string text=std::move(recompiler.out);
    if(text.find("sfrTextureLod")!=std::string::npos) {
        size_t body=text.find("\n{",text.find(" shaderMain("));
        if(body==std::string::npos)throw std::runtime_error("missing texture LOD shader body");
        text.insert(body+2,"\n\tfloat sfrTextureLod = 0.0;");
    }
    if(palette) {
        auto adapted=sfr::apply_vertex_palette(*palette,text);
        if(!adapted)throw std::runtime_error("legacy palette adapter could not find its fetches");
        text=std::move(*adapted);
    }
    if(auto deduped=sfr::dedupe_vertex_inputs(text))text=std::move(*deduped);
    if(auto loops=sfr::add_loop_constants(text))text=std::move(*loops);
    auto reflection=reflect(c,bytes,text,context.fetches);
    if(options.live_viewport()) {
        text="#ifdef __spirv__\n#define sfrTextureInfo(i) vk::RawBufferLoad<float4>(g_PushConstants.SharedConstants + 352 + (i)*16)\n#else\n#define sfrTextureInfo(i) sfrTextureInfoData[i]\n#endif\n"+text;
        replace_all(text,"DEFINE_SHARED_CONSTANTS();","DEFINE_SHARED_CONSTANTS(); float4 sfrTextureInfoData[16] : packoffset(c22);");
    }
    if(c.type==ShaderType::vertex && options.raw_fetch()) {
        size_t at=text.find("struct VertexShaderInput"),end=text.find("\n};",at);
        if(at==std::string::npos || end==std::string::npos)throw std::runtime_error("missing VS input structure");
        text.replace(at,end+3-at,"#define SFR_FETCH_COUNT "+std::to_string(std::max(size_t(1),reflection.vertex_fetches.size()))+
            "\n"+raw_fetch_hlsl+"\nstruct VertexShaderInput { uint unused; };\n");
        replace_all(text,"VertexShaderInput input","uint sfrVertexId : SV_VertexID");
        replace_all(text,"float4 r0 = 0.0;","float4 r0 = float4(float(sfrVertexId), 0, 0, 0);");
        reflection.fetch_descriptor_bytes=48*uint32_t(reflection.vertex_fetches.size());
    }
    if(c.type==ShaderType::vertex && options.live_viewport()) {
        // Preserve the vendor shared ABI; the live extension occupies c20/c21.
        text="#ifdef __spirv__\n#define sfrScreenScale vk::RawBufferLoad<float2>(g_PushConstants.SharedConstants + 320)\n#define sfrFlipZ vk::RawBufferLoad<uint>(g_PushConstants.SharedConstants + 328)\n#define sfrVte vk::RawBufferLoad<uint>(g_PushConstants.SharedConstants + 332)\n#define sfrScreenOffset vk::RawBufferLoad<float2>(g_PushConstants.SharedConstants + 336)\n#endif\n"+text;
        const std::string fields="float2 sfrScreenScale : packoffset(c20.x); uint sfrFlipZ : packoffset(c20.z); uint sfrVte : packoffset(c20.w); float2 sfrScreenOffset : packoffset(c21.x);";
        replace_all(text,"DEFINE_SHARED_CONSTANTS();","DEFINE_SHARED_CONSTANTS(); " + fields);
        const std::string clip="if (g_ClipPlaneEnabled)";
        if(text.find(clip)==std::string::npos)throw std::runtime_error("missing live VS clip epilogue");
        replace_all(text,clip,
            "if ((sfrVte & 1024u) == 0) output.oPos.w = rcp(output.oPos.w); "
            "if ((sfrVte & 256u) != 0) output.oPos.xy *= output.oPos.w; "
            "if ((sfrVte & 512u) != 0) output.oPos.z *= output.oPos.w; "
            "if (any(sfrScreenScale != 0.0)) output.oPos.xy = output.oPos.xy * sfrScreenScale + sfrScreenOffset * output.oPos.w; " + clip);
        const std::string original="output.oPos.xy += g_HalfPixelOffset * output.oPos.w;";
        if(text.find(original)==std::string::npos)throw std::runtime_error("missing live VS epilogue");
        replace_all(text,original,
            original + " if (sfrFlipZ != 0) output.oPos.z = output.oPos.w - output.oPos.z;");
    }
    if(c.type==ShaderType::pixel && options.live_viewport()) {
        text="#ifdef __spirv__\n#define sfrAlphaFunction vk::RawBufferLoad<uint>(g_PushConstants.SharedConstants + 320)\n#endif\n"+text;
        text="#ifdef __spirv__\n#define sfrTargetScale vk::RawBufferLoad<float4>(g_PushConstants.SharedConstants + 608)\n#endif\n"+text;
        replace_all(text,"DEFINE_SHARED_CONSTANTS();","DEFINE_SHARED_CONSTANTS(); uint sfrAlphaFunction : packoffset(c20.x); float4 sfrTargetScale : packoffset(c38);");
        const std::string original="clip(output.oC0.w - g_AlphaThreshold);";
        if(text.find(original)==std::string::npos)throw std::runtime_error("missing live PS alpha epilogue");
        // RB_COLORCONTROL bits 0..2 use the same NEVER..ALWAYS order as depth comparison.
        replace_all(text,original,
            "clip((sfrAlphaFunction == 0 ? false : sfrAlphaFunction == 1 ? output.oC0.w < g_AlphaThreshold : "
            "sfrAlphaFunction == 2 ? output.oC0.w == g_AlphaThreshold : sfrAlphaFunction == 3 ? output.oC0.w <= g_AlphaThreshold : "
            "sfrAlphaFunction == 4 ? output.oC0.w > g_AlphaThreshold : sfrAlphaFunction == 5 ? output.oC0.w != g_AlphaThreshold : "
            "sfrAlphaFunction == 6 ? output.oC0.w >= g_AlphaThreshold : true) ? 1.0 : -1.0);");
        std::string scale;const auto outputs=be32(bytes,c.shader+28);
        for(unsigned i=0;i<4;++i)if(outputs&(1u<<i))scale+="output.oC"+std::to_string(i)+" *= sfrTargetScale["+std::to_string(i)+"]; ";
        replace_all(text,"return output;",scale+"return output;");
    }
    if(specialize) {
        replace_all(text,"uint g_SpecConstants();","uint g_SpecConstants() { return "+std::to_string(options.specialization())+"u; }");
        replace_all(text,"[[vk::constant_id(0)]] const uint g_SpecConstants = 0;",
            "static const uint g_SpecConstants = "+std::to_string(options.specialization())+"u;");
    }
    if(c.type==ShaderType::pixel) {
        if(shadow_gate_mode()!="off")apply_shadow_gate(text,make_key(bytes,options),shadow_gate_mode());
        if(ps_diagnostic().active()) {
            const auto key=make_key(bytes,options);
            apply_ps_diagnostic(text,key,ps_diagnostic());log_ps_diagnostic(key);
        }
    }
    return {std::move(text),std::move(reflection),recompiler.specConstantsMask};
}
TranslatedShader translate(std::span<const uint8_t> bytes,TranslationOptions options) {
    using Clock=std::chrono::steady_clock;
    auto start=Clock::now();auto hlsl=translate_hlsl(bytes,options);auto emitted=Clock::now();
    ShaderType type=(be32(bytes,0)&1) ? ShaderType::vertex : ShaderType::pixel;
    auto profile=type==ShaderType::vertex ? L"vs_6_0" : L"ps_6_0";
    TranslatedShader result; result.reflection=std::move(hlsl.reflection);
    result.dxil=compile_hlsl(hlsl.source,profile,false);auto dxil=Clock::now();
    result.spirv=compile_hlsl(hlsl.source,profile,true);auto spirv=Clock::now();
    const auto ms=[](auto a,auto b){return std::chrono::duration<double,std::milli>(b-a).count();};
    result.translation_ms=ms(start,emitted);result.dxil_ms=ms(emitted,dxil);result.spirv_ms=ms(dxil,spirv);
    return result;
}
}
