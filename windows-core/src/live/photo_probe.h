// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "interp.h"
#include "../diagnostics.h"
#include "../shaders/shader_library.h"
#include "photo_audit.h"
#include <charconv>
#include <cstring>

namespace core::live::photo {
struct Offset {
    interp::Delta camera;
    bool zero=true;
    double fov=0;
    bool unchanged() const {return zero && !fov;}
    interp::M4 back=interp::ident(),rotation=interp::ident(),forward=interp::ident();
};
inline interp::M4 orientation(double yaw,double pitch,double roll) {
    constexpr double deg=3.14159265358979/180;
    return interp::mul(interp::rot_matrix({yaw*deg,0,1,0},1),
        interp::mul(interp::rot_matrix({pitch*deg,1,0,0},1),interp::rot_matrix({roll*deg,0,0,1},1)));
}
inline Offset offset(const std::array<double,6>& v,double fov=0) {
    auto camera=orientation(v[3],v[4],v[5]);
    for(unsigned i=0;i<3;++i)camera[i][3]=v[i];
    Offset out{interp::decompose(camera),std::all_of(v.begin(),v.end(),[](double x){return x==0;})};
    out.fov=fov;
    out.forward=camera;interp::inv(camera,out.back);out.rotation=out.back;
    for(unsigned i=0;i<3;++i)out.rotation[i][3]=0;
    return out;
}
inline Offset parse(std::string_view text) {
    float v[6];
    for(unsigned i=0;i<6;++i) {
        const auto end=text.find(',');const auto field=text.substr(0,end);
        const auto result=std::from_chars(field.data(),field.data()+field.size(),v[i]);
        if(field.empty() || result.ec!=std::errc{} || result.ptr!=field.data()+field.size() || !std::isfinite(v[i]) ||
           (i<5 && end==std::string_view::npos) || (i==5 && end!=std::string_view::npos))
            throw std::runtime_error("CORE_PHOTO_PROBE requires dx,dy,dz,yaw,pitch,roll (six finite floats)");
        if(i<5)text.remove_prefix(end+1);
    }
    return offset({v[0],v[1],v[2],v[3],v[4],v[5]});
}
inline std::vector<Offset> parse_offsets(std::string_view text) {
    std::vector<Offset> offsets;
    for(;;) {
        if(offsets.size()==16)throw std::runtime_error("CORE_PHOTO_PROBE accepts at most 16 offsets separated by /");
        const auto end=text.find('/');offsets.push_back(parse(text.substr(0,end)));
        if(end==std::string_view::npos)return offsets;
        text.remove_prefix(end+1);
    }
}
enum class Reason {none,light_camera,ui_layout,screen_space,offscreen,no_shader,no_transform,no_projection,
    invalid_matrix,invalid_palette,offset_off,zero_offset,hidden_2d,projection_dependency,count};
inline constexpr const char* reason_name(Reason r) {
    constexpr const char* names[]={"moved","light_camera","ui_layout","screen_space","offscreen","no_shader",
        "no_position_transform","no_scene_projection","invalid_matrix","invalid_palette","offset_off","zero_offset","hidden_2d","projection_dependency"};
    return names[unsigned(r)];
}
// Cache register locations at shader registration, never search names on the draw path.
struct Slot {uint32_t reg=0,count=0;};
struct Shader {
    uint64_t hash=0;bool fetched_bones=false,reflected=false;
    Slot mv,mvp,projection,normal,bones,bone_normals,shadow_projector;
    std::array<Slot,3> dirs{};
    std::string names;
    struct Suspect {Slot slot;std::string name;bool projection=false;};
    bool unsafe_fov=false;
    std::vector<Suspect> suspects;
    std::string unpatched;
    std::vector<interp::ConstEntry> audit_constants; // Registration only; the optional audit filters actual reads.
    Shader()=default;
    Shader(const interp::Table& table,uint64_t hash=0):hash(hash),audit_constants(table.entries) {
        for(const auto& e:table.entries) {
            const Slot slot{e.reg,e.count};
            if(e.name=="u_ProjectionMatrix")projection=slot;
            if(e.rule==interp::Rule::mv)mv=slot;
            else if(e.rule==interp::Rule::proj)mvp=slot;
            else if(e.rule==interp::Rule::normal)normal=slot;
            else if(e.rule==interp::Rule::bones)bones=slot;
            else if(e.rule==interp::Rule::bone_normals)bone_normals=slot;
            else if(e.rule==interp::Rule::dir) {
                // LightSource[0..2] are colors, even when their RGB happens to have unit length.
                if(e.name=="u_LightSource" && e.count==4)dirs[1]={e.reg+3,1};
                else if(e.name=="g_olsSunDir" && e.count==1)dirs[0]=slot;
                else if(e.name=="g_hlGroundUp" && e.count==1)dirs[2]=slot;
            }
            // Reflection has register use, not data flow. These slices project view position; other rows include UVs/reflections.
            // shortcut: only verified bytecode is recognized; verify the position-to-shadow output before adding a hash.
            if(e.rule==interp::Rule::texmat && e.count>=8 &&
                (((hash==0xF50534A3751C9E13ull || hash==0x5D44EE84E7E14113ull) && e.reg==8) ||
                 (hash==0xE8ECEFD5EF7BD3ADull && e.reg==214)))shadow_projector={e.reg+4,4};
            // Rider: skinned view position -> TextureMatrix[12..15] -> TEXCOORD6 -> 4853DAAF62D747ED shadow samplers.
            if(e.name=="u_TextureMatrix" && hash==0x44CF78CC2CA135EBull && e.reg==116 && e.count==16)
                shadow_projector={e.reg+12,4};
            std::string lower=e.name;for(char& c:lower)if(c>='A' && c<='Z')c+=char('a'-'A');
            const bool other_projection=e.rule!=interp::Rule::proj && e.name!="u_ProjectionMatrix" &&
                (lower.find("proj")!=std::string::npos || lower.find("inverse")!=std::string::npos);
            if((e.rule==interp::Rule::texmat && !shadow_projector.count) || e.name=="u_DualParaboloidMatrix" ||
                e.name=="g_TextureMtx" || e.name=="gLightDir" || e.name.starts_with("lightDirection") ||
                other_projection || e.name=="c_modelview" || e.name=="u_Fog" || e.name=="g_rimLightParam")
                suspects.push_back({slot,e.name+":"+std::to_string(e.reg)+"+"+std::to_string(e.count),other_projection});
            if(!names.empty())names+=',';
            names+=e.name+":"+std::to_string(e.reg)+"+"+std::to_string(e.count);
        }
        note_unpatched();
    }
    void note_unpatched() {
        unpatched.clear();unsafe_fov=false;
        for(const auto& s:suspects)if(s.slot.count) {
            if(!unpatched.empty())unpatched+=',';
            unpatched+=s.name;unsafe_fov|=s.projection;
        }
    }
    void use(std::span<const sfr::shaders::ConstantRange> ranges) {
        if(reflected)return;
        const auto active=[&](Slot& slot) {
            if(std::none_of(ranges.begin(),ranges.end(),[&](auto r){return slot.reg<r.first+r.count && r.first<slot.reg+slot.count;}))slot.count=0;
        };
        active(mv);active(mvp);active(projection);active(normal);active(bones);active(bone_normals);active(shadow_projector);for(auto& d:dirs)active(d);
        for(auto& s:suspects)active(s.slot);
        note_unpatched();
        reflected=true;
    }
};
inline bool finite(const interp::M4& m) {
    for(const auto& row:m)for(double x:row)if(!std::isfinite(x))return false;
    return true;
}
inline bool same(const interp::M4& a,const interp::M4& b) {
    for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j)
        if(std::abs(a[i][j]-b[i][j])>1e-4*std::max(1.0,std::abs(b[i][j])))return false;
    return true;
}
inline unsigned patch_dirs(const Shader& s,const Offset& offset,float* bank) {
    if(offset.zero)return 0;
    unsigned patched=0;
    for(const auto& d:s.dirs)if(d.count) {
        float* r=bank+4*d.reg;const double v[3]={r[0],r[1],r[2]};
        if(!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2]))continue;
        for(unsigned i=0;i<3;++i)r[i]=float(offset.rotation[i][0]*v[0]+offset.rotation[i][1]*v[1]+offset.rotation[i][2]*v[2]);
        ++patched;
    }
    return patched;
}
struct Projection {
    interp::M4 matrix=interp::ident(),inverse=interp::ident();bool valid=false;
    double fov() const {return valid?2*std::atan(std::abs(matrix[3][2]/matrix[1][1]))*180/3.14159265358979:0;}
    interp::M4 with_fov(double degrees) const {
        auto p=matrix;
        if(!degrees || std::abs(degrees-fov())<1e-7)return p;
        const double scale=std::abs(p[3][2]/p[1][1])/std::tan(std::clamp(degrees,20.0,90.0)*3.14159265358979/360);
        p[0][0]*=scale;p[1][1]*=scale;return p;
    }
    bool set(const interp::M4& p) {
        if(!finite(p) || std::abs(p[1][1])<1e-8 || std::abs(p[3][0])>1e-4 || std::abs(p[3][1])>1e-4 ||
           std::abs(p[3][2])<1e-4 || std::abs(p[3][3])>1e-4 || !interp::inv(p,inverse))return false;
        matrix=p;valid=true;return true;
    }
};
// Row registers / column vectors: MVP=P*MV. View-space palettes already contain MV, so move the bones
// OR the MVP, never both. A view-to-light projector must undo that camera change before sampling the frozen shadow.
inline Reason patch(const Shader& s,const Offset& offset,float* bank,bool write,Projection& scene) {
    using namespace interp;
    if(offset.fov && s.unsafe_fov)return Reason::projection_dependency;
    M4 view,clip;
    Projection projection;
    if(s.bones.count) {
        if(s.bones.count%4 || s.bone_normals.count%3)return Reason::invalid_palette;
        if(s.projection.count==4) {
            if(projection.set(load(bank,s.projection.reg,4)))scene=projection;
            else if(offset.fov)return Reason::invalid_matrix;
        } else if(offset.fov)return Reason::no_projection;
        bool any=offset.zero;
        for(uint32_t k=0;!offset.zero && k<s.bones.count;k+=4) {
            const auto bone=load(bank,s.bones.reg+k,4);
            // Unused entries in a declared palette can be zero or stale; they must not reject its live bones.
            if(finite(bone) && affine(bone))any=true;
        }
        if(!any)return Reason::invalid_palette;
    } else {
        if(s.mvp.count!=4)return Reason::no_transform;
        clip=load(bank,s.mvp.reg,4);
        if(!finite(clip))return Reason::invalid_matrix;
        if(s.mv.count>=3 && s.mv.count<=4) {
            view=load(bank,s.mv.reg,s.mv.count);M4 inverse;
            if(!finite(view) || !affine(view))return Reason::invalid_matrix;
            if(inv(view,inverse)) {
                const auto p=mul(clip,inverse);
                if(affine(p))return Reason::screen_space;
                if(!projection.set(p))return Reason::invalid_matrix;
                scene=projection;
            } else {
                // Flattened receiver/blob geometry can have a singular MV; verify it against the scene P.
                if(!scene.valid)return Reason::no_projection;
                if(!same(clip,mul(scene.matrix,view)))return Reason::invalid_matrix;
                projection=scene;
            }
        } else {
            if(affine(clip))return Reason::screen_space;
            if(!scene.valid)return Reason::no_projection;
            projection=scene;view=mul(scene.inverse,clip);
            if(!finite(view) || !affine(view))return Reason::invalid_matrix;
        }
    }
    if(s.shadow_projector.count && !finite(load(bank,s.shadow_projector.reg,4)))return Reason::invalid_matrix;
    if(!write || offset.unchanged())return Reason::none;
    const auto new_projection=projection.with_fov(offset.fov);
    if(offset.zero && same(new_projection,projection.matrix) && std::abs(projection.fov()-offset.fov)<1e-7)return Reason::none;
    // FOV touches a fixed number of registers; palettes only need the existing camera-motion patch.
    if(s.projection.count==4 && offset.fov) {
        Projection declared;
        if(!declared.set(load(bank,s.projection.reg,4)))return Reason::invalid_matrix;
        store(bank,s.projection.reg,4,declared.with_fov(offset.fov));
    }
    if(s.bones.count) {
        for(uint32_t k=0;!offset.zero && k<s.bones.count;k+=4) {
            const auto bone=load(bank,s.bones.reg+k,4);
            if(finite(bone) && affine(bone))store(bank,s.bones.reg+k,4,mul(offset.back,bone));
        }
        for(uint32_t k=0;!offset.zero && k<s.bone_normals.count;k+=3)store(bank,s.bone_normals.reg+k,3,mul(offset.rotation,load(bank,s.bone_normals.reg+k,3,3)),3);
    } else {
        const auto moved=mul(offset.back,view);
        if(!offset.zero && s.mv.count>=3 && s.mv.count<=4)store(bank,s.mv.reg,s.mv.count,moved);
        // Also handles CPU-built view-space UP/dynamic vertices: their MVP is just P.
        store(bank,s.mvp.reg,4,mul(new_projection,mul(offset.back,mul(projection.inverse,clip))));
    }
    if(!offset.zero && s.shadow_projector.count) {
        // T' * (C^-1 * MV) = T * MV: light-space coordinates stay fixed while screen-space geometry moves.
        store(bank,s.shadow_projector.reg,4,mul(load(bank,s.shadow_projector.reg,4),offset.forward));
    }
    if(!offset.zero && s.normal.count>=3)store(bank,s.normal.reg,3,mul(offset.rotation,load(bank,s.normal.reg,3,3)),3);
    patch_dirs(s,offset,bank);
    return Reason::none;
}
inline audit::Sample audit_sample(const Shader& s,const float* bank,const Projection& scene,
    std::span<const sfr::shaders::ConstantRange> used,bool pixel=false) {
    audit::Sample out;out.constants=s.names;
    const auto save=[&](Slot slot,std::string& text,std::string& affine) {
        if(slot.count>=3 && slot.count<=4 && slot.reg+slot.count<=256) {
            const auto m=interp::load(bank,slot.reg,slot.count);text=audit::matrix(m);
            affine=interp::affine(m)?"1":"0";
        }
    };
    save(s.mv,out.mv,out.mv_affine);save(s.mvp,out.mvp,out.mvp_affine);
    if(scene.valid)out.scene_p=audit::matrix(scene.matrix);
    for(const auto& e:s.audit_constants)if(e.name=="u_ProjectionMatrix") {
        save({e.reg,e.count},out.p,out.p_affine);out.projection_source="declared u_ProjectionMatrix";
    }
    if(s.mvp.count==4 && s.mv.count>=3 && s.mv.count<=4) {
        interp::M4 inverse;
        if(interp::inv(interp::load(bank,s.mv.reg,s.mv.count),inverse)) {
            const auto p=interp::mul(interp::load(bank,s.mvp.reg,4),inverse);
            out.p=audit::matrix(p);out.p_affine=interp::affine(p)?"1":"0";out.projection_source="MVP * inverse(MV)";
            out.decision="P row3="+audit::numbers(p[3])+"; affine: abs(x,y,z)<1e-4, abs(w-1)<1e-4";
        } else out.decision="MV singular; compare MVP with scene_P * MV (relative tolerance 1e-4)";
    } else if(s.mvp.count==4) {
        const auto clip=interp::load(bank,s.mvp.reg,4);
        out.decision="MVP row3="+audit::numbers(clip[3])+"; affine: abs(x,y,z)<1e-4, abs(w-1)<1e-4";
        if(scene.valid){out.p=out.scene_p;out.p_affine="0";out.projection_source="cached scene P";
            const auto mv=interp::mul(scene.inverse,clip);out.mv=audit::matrix(mv);out.mv_affine=interp::affine(mv)?"1":"0";}
    }
    out.decision+="; MV_rows="+std::to_string(s.mv.count)+" MVP_rows="+std::to_string(s.mvp.count)+
        " scene_P_valid="+std::to_string(scene.valid)+"; perspective P requires finite/invertible, row3 x,y,w near 0 and abs(z)>=1e-4";
    if(s.shadow_projector.count)out.decision+="; shadow_projector="+audit::matrix(interp::load(bank,s.shadow_projector.reg,4));
    out.palette_total=s.bones.count/4;out.palette_remainder=s.bones.count%4;
    for(unsigned i=0;i<out.palette_total;++i) {
        const auto bone=interp::load(bank,s.bones.reg+4*i,4);
        bool zero=true;
    for(const auto& row:bone)for(double x:row)zero&=x==0;
        if(zero)++out.palette_zero;
        else if(finite(bone) && interp::affine(bone))++out.palette_affine;
        else {++out.palette_nonaffine;if(out.first_nonaffine<0){out.first_nonaffine=int(i);out.first_nonaffine_matrix=audit::matrix(bone);}}
    }
    out.decision+="; bone_normal_rows="+std::to_string(s.bone_normals.count);
    if(s.fetched_bones)out.fetched_palette="stream1: not constant palette; contents not sampled";
    const auto patched=[&](uint32_t reg) {
        const auto has=[&](Slot slot){return reg>=slot.reg && reg-slot.reg<slot.count;};
        if(!pixel) {
            if(s.bones.count) {if(has(s.bones)||has(s.bone_normals)||has(s.projection))return true;}
            else if(has(s.mv)||has(s.mvp))return true;
            if((s.normal.count>=3 && has({s.normal.reg,3})) || has(s.shadow_projector))return true;
        }
        return std::any_of(s.dirs.begin(),s.dirs.end(),[&](Slot slot) {
            return has(slot) && std::isfinite(bank[4*slot.reg]) && std::isfinite(bank[4*slot.reg+1]) && std::isfinite(bank[4*slot.reg+2]);
        });
    };
    for(const auto& e:s.audit_constants) {
        std::string lower=e.name;for(char& c:lower)if(c>='A' && c<='Z')c+=char('a'-'A');
        bool suspect=false;
        for(const auto token:{"view","camera","eye","billboard","lens","flare","fog","dir","pos","matrix","mtx","groundup","rimlight"})
            suspect|=lower.find(token)!=std::string::npos;
        if(!suspect)continue;
        for(uint32_t r=e.reg;r<e.reg+e.count;++r)if(!patched(r) && std::any_of(used.begin(),used.end(),[&](auto range){return r>=range.first && r-range.first<range.count;})) {
            if(!out.vs_suspects.empty())out.vs_suspects+=';';
            out.vs_suspects+=e.name+":"+std::to_string(e.reg)+"+"+std::to_string(e.count);break;
        }
    }
    return out;
}
struct Probe {
    std::unique_ptr<audit::Session> audit;
    std::vector<Offset> offsets;
    unsigned index=0,wanted=0;
    bool paused=false,was_paused=false;
    bool enabled=false,manual=false;
    Offset current;
    uint64_t frame=0,last_trace=0;
    uint32_t draws=0,patched=0,unknown=0,shadow=0,resolves=0,scene=0;
    uint32_t moved=0,up_moved=0,bones=0,hidden=0,left=0,projected_shadow=0,ps_dirs=0;
    Projection projection;
    std::unordered_map<uint32_t,Shader> shaders;
    std::array<uint64_t,40> seen{};size_t seen_count=0;
    struct Left {uint32_t draws=0,up=0;std::array<uint32_t,unsigned(Reason::count)> reasons{};std::string names,unpatched;};
    std::unordered_map<uint64_t,Left> left_shaders;
    bool listed=false;
    explicit Probe(std::vector<Offset> offsets):offsets(std::move(offsets)) {}
    void step() {if(!offsets.empty())wanted=wanted==offsets.size()?0:wanted+1;}
    void camera(bool active,const Offset& value) {
        if(audit && manual && !active)audit->flush();
        if(active && !manual)projection={};
        manual=active;current=value;enabled=paused && (manual || !offsets.empty());
    }
    void pause(bool value) {
        if(audit && !value && was_paused)audit->flush();
        if(audit && value!=was_paused)core::diagnostic_log("LIVE photo_audit paused=%u\n",unsigned(value));
        paused=value;
        enabled=paused && (manual || !offsets.empty());
        if(paused && !was_paused){seen_count=0;last_trace=frame;listed=false;left_shaders.clear();projection={};}
        was_paused=paused;
    }
    void shader(uint32_t object,uint64_t hash,std::span<const std::byte> bytes) {
        shaders[object]=Shader{interp::parse_table(bytes),hash};
    }
    void skipped(const Shader& s,const char* reason) {
        if(seen_count==seen.size() || std::find(seen.begin(),seen.begin()+seen_count,s.hash)!=seen.begin()+seen_count)return;
        seen[seen_count++]=s.hash;
        core::diagnostic_log("LIVE photo_probe_shader hash=%016llX reason=%s\n",s.hash,reason);
    }
    bool draw(uint32_t vs,uint32_t ps,float* bank,Reason excluded,bool up,bool depth,
        const std::vector<sfr::shaders::ConstantRange>* used=nullptr,float* ps_bank=nullptr,
        const std::vector<sfr::shaders::ConstantRange>* ps_used=nullptr,
        audit::Fullscreen fullscreen=audit::Fullscreen::unknown,bool resolved=false) {
        if(!enabled)return false;
        const bool on=manual || index!=0;const auto& offset=manual?current:offsets[index?index-1:0];
        ++draws;
        const auto v=shaders.find(vs),p=shaders.find(ps);
        if(v!=shaders.end() && used)v->second.use(*used);
        if(p!=shaders.end() && ps_bank && ps_used)p->second.use(*ps_used);
        const auto record_left=[&](const Shader& s,Reason reason) {
            if(listed)return;
            auto& item=left_shaders[s.hash];
            if(!item.draws){item.names=s.names;item.unpatched=s.unpatched;}
            ++item.draws;item.up+=up;++item.reasons[unsigned(reason)];
        };
        const auto unmoved=[&](Reason reason) {
            if(manual && !resolved && fullscreen==audit::Fullscreen::no && (reason==Reason::ui_layout || reason==Reason::screen_space)) {
                ++hidden;reason=Reason::hidden_2d;
            } else ++left;
            if(v!=shaders.end())record_left(v->second,reason);
            else record_left(Shader{},reason);
            return false;
        };
        if(excluded!=Reason::none) {
            if(excluded==Reason::light_camera)++shadow;
            return unmoved(excluded);
        }
        if(depth)++scene; // Fresh main-view geometry is redraw evidence even when its camera constants have no rule.
        if(offset.fov && p!=shaders.end() && (p->second.unsafe_fov || p->second.projection.count || p->second.mvp.count))
            return unmoved(Reason::projection_dependency);
        const auto reason=v==shaders.end()?Reason::no_shader:patch(v->second,offset,bank,on,projection);
        if(reason!=Reason::none) {
            if(reason!=Reason::screen_space)++unknown;
            return unmoved(reason);
        }
        if(!depth)++scene;if(on)++patched;
        if(!on || offset.unchanged())return unmoved(on?Reason::zero_offset:Reason::offset_off);
        if(p!=shaders.end() && ps_bank)ps_dirs+=patch_dirs(p->second,offset,ps_bank);
        if(!v->second.unpatched.empty())record_left(v->second,Reason::none);
        if(p!=shaders.end() && !p->second.unpatched.empty())record_left(p->second,Reason::none);
        ++moved;up_moved+=up;bones+=v->second.bones.count!=0 || v->second.fetched_bones;
        projected_shadow+=v->second.shadow_projector.count!=0;return true;
    }
    void end(uint64_t id) {
        if(audit)audit->flush(false);
        frame=id;
        if(paused && draws && !listed && (id-last_trace>=60 || index!=wanted)) {
            for(const auto& [hash,item]:left_shaders) {
                std::string reasons;
                for(unsigned i=0;i<unsigned(Reason::count);++i)if(item.reasons[i]) {
                    if(!reasons.empty())reasons+=',';
                    reasons+=std::string(reason_name(Reason(i)))+":"+std::to_string(item.reasons[i]);
                }
                core::diagnostic_log("LIVE photo_probe_left index=%u frame=%llu hash=%016llX draws=%u up=%u reason=%s constants=%s suspected_view_dependence=%s\n",
                    index,id,hash,item.draws,item.up,reasons.c_str(),item.names.c_str(),item.unpatched.empty()?"none":item.unpatched.c_str());
            }
            core::diagnostic_log("LIVE photo_probe_left_list index=%u frame=%llu shaders=%zu listed=%zu omitted=%zu\n",
                index,id,left_shaders.size(),left_shaders.size(),size_t(0));
            listed=true;
        }
        if(paused && id-last_trace>=60) {
            core::diagnostic_log("LIVE photo_probe_trace frame=%llu draws=%u patched=%u skipped_unknown=%u shadow=%u resolves=%u redrawn=%u moved=%u up_moved=%u bones=%u hidden=%u left=%u projected_shadow=%u ps_dirs=%u\n",
                id,draws,patched,unknown,shadow,resolves,unsigned(scene!=0),moved,up_moved,bones,hidden,left,projected_shadow,ps_dirs);last_trace=id;
        }
        draws=patched=unknown=shadow=resolves=scene=0;
        moved=up_moved=bones=hidden=left=projected_shadow=ps_dirs=0;
        left_shaders.clear();
        if(index!=wanted) {
            if(audit && !wanted)audit->flush();
            index=wanted;seen_count=0;listed=false;last_trace=id;
            core::diagnostic_log("LIVE photo_probe on=%u index=%u frame=%llu paused=%u\n",unsigned(index!=0),index,id,unsigned(paused));
        }
    }
};
}
