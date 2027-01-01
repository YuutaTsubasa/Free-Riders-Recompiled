// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "interp.h"
#include "../diagnostics.h"
#include <chrono>
#include <bit>
#include <compare>
#include <fstream>
#include <filesystem>
#include <iomanip>
#include <map>
#include <sstream>

namespace core::live::photo::audit {
inline std::string hex(uint64_t n) {
    std::ostringstream out;out<<std::hex<<std::uppercase<<std::setfill('0')<<std::setw(16)<<n;return out.str();
}
template<class T> std::string numbers(const T& values) {
    std::ostringstream out;out<<std::setprecision(9);
    for(const auto& v:values){if(out.tellp()>0)out<<' ';out<<v;}return out.str();
}
inline std::string matrix(const interp::M4& m) {
    std::array<double,16> values{};for(unsigned i=0;i<16;++i)values[i]=m[i/4][i%4];return numbers(values);
}
inline std::array<double,4> position(std::span<const std::byte> bytes,size_t at,unsigned components,unsigned endian) {
    if(at%4 || components<1 || components>4 || endian>3 || at>bytes.size() || 4*components>bytes.size()-at)
        throw std::runtime_error("audit position outside float fetch");
    std::array<double,4> v{0,0,0,1};const unsigned swizzle=endian==1?1:endian==2?3:endian==3?2:0;
    for(unsigned c=0;c<components;++c) {
        uint32_t bits=0;for(unsigned b=0;b<4;++b)bits|=uint32_t(bytes[(at+4*c+b)^swizzle])<<(8*b);
        v[c]=std::bit_cast<float>(bits);
    }
    return v;
}
enum class Target {unknown,scene_colour,shadow_map,other_offscreen,swap_ui};
enum class Fullscreen {unknown,no,yes};
inline const char* fullscreen_name(Fullscreen f) {
    constexpr const char* names[]={"unknown","no","yes"};return names[unsigned(f)];
}
inline Fullscreen fullscreen(const std::array<double,3>& low,const std::array<double,3>& high) {
    for(unsigned i=0;i<3;++i)if(!std::isfinite(low[i]) || !std::isfinite(high[i]) || low[i]>high[i])return Fullscreen::unknown;
    return low[0]<=-1+1e-4 && low[1]<=-1+1e-4 && high[0]>=1-1e-4 && high[1]>=1-1e-4?Fullscreen::yes:Fullscreen::no;
}
inline const char* target_name(Target t) {
    constexpr const char* names[]={"unknown","scene-colour","shadow-map","other-offscreen","swap/UI"};return names[unsigned(t)];
}
struct Evidence {
    bool submitted=false,moved=false,hidden=false,depth_test=false,depth_write=false,ui_identity=false;
    bool vs_suspect=false,ps_suspect=false,partial_palette=false,reflection_known=false;
    Target target=Target::unknown;
    Fullscreen fullscreen=Fullscreen::unknown;
};
inline const char* classify(const Evidence& e) {
    if(e.hidden)return "hidden-2d";
    if(!e.submitted)return "unknown";
    // Only the renderer's known light-camera surfaces are expected. Offscreen effects may feed the scene.
    if(e.target==Target::shadow_map)return "expected-offscreen";
    if(e.ui_identity)return "unknown"; // A retained guest overlay is not frozen world geometry.
    if(e.moved)return e.vs_suspect || e.ps_suspect || e.partial_palette || !e.reflection_known?"moved-suspect":"moved-ok";
    if(e.fullscreen==Fullscreen::no && (e.target==Target::scene_colour || e.target==Target::swap_ui))return "stuck-3d";
    return "unknown";
}
struct Key {
    uint64_t vs=0,ps=0;
    std::string reason,target,geometry,classification,stage;
    uint32_t primitive=0,depth=0,blend_flags=0;
    bool palette_partial=false;
    Fullscreen fullscreen=Fullscreen::unknown;
    std::array<uint32_t,4> blend{},blend_factor{},write_mask{};
    auto operator<=>(const Key&) const = default;
};
struct Sample {
    std::string offset,constants,vs_suspects,ps_suspects;
    std::string mv,mvp,p,scene_p,mv_affine,mvp_affine,p_affine,projection_source,decision;
    uint32_t palette_total=0,palette_zero=0,palette_affine=0,palette_nonaffine=0,palette_remainder=0;
    int first_nonaffine=-1;
    std::string first_nonaffine_matrix,palette_action="none",fetched_palette="none";
    std::string target_handles,target_extent,vte,layout,site,submission;
    std::string clip_bbox,ndc_bbox,w_range,vertex_space="unavailable",vertex_status="unavailable",texture_hashes;
};
struct Entry {
    uint64_t draws=0,frames=0,last_frame=UINT64_MAX,sample_frame=0;
    Sample sample;
};
struct Sampler {
    bool sampled=false,enabled=false;
    double next=0;
    interp::M4 previous{};
    // Four seconds keeps even a 160 ms full audit below 1 ms/frame at 60 Hz; stationary views need one sample.
    bool begin(bool active,bool zero,const interp::M4& offset,double now) {
        enabled=false;
        if(!active || zero){sampled=false;return false;}
        if(sampled && (now<next || previous==offset))return false;
        previous=offset;sampled=true;next=now+4;return enabled=true;
    }
};
class Session {
    std::ofstream file;
    std::chrono::steady_clock::time_point last_flush=std::chrono::steady_clock::now();
    static void csv(std::ostream& out,const std::vector<std::string>& cells) {
        bool first=true;for(const auto& cell:cells) {
            if(!first)out<<',';first=false;out<<'"';
            for(char c:cell){if(c=='"')out<<'"';out<<c;}out<<'"';
        }out<<'\n';
    }
public:
    Sampler sampler;
    std::string tag;
    std::map<Key,Entry> entries;
    explicit Session(const std::string& path,std::string tag={}):tag(std::move(tag)) {
        // Never silently replace an earlier audit, including an empty one.
        if(std::filesystem::exists(path))throw std::runtime_error("CORE_PHOTO_AUDIT file already exists: "+path);
        file.open(path,std::ios::out|std::ios::binary);
        if(!file)throw std::runtime_error("Cannot open CORE_PHOTO_AUDIT: "+path);
        csv(file,{"schema","source","stage","vs","ps","reason","target","geometry","primitive","depth_test","depth_write","depth_state","blend_flags","blend_state","blend_factor_bits","write_mask","classification","palette_partial","draws","frames_seen","sample_frame","offset_matrix","constants","vs_unpatched_suspects","ps_unpatched_suspects","MV","MVP","P","scene_P","MV_affine","MVP_affine","P_affine","projection_source","decision","palette_total","palette_zero","palette_affine","palette_nonaffine","palette_remainder_rows","first_nonaffine_slot","first_nonaffine_matrix","palette_action","fetched_palette","target_handles","target_extent","vte","layout","site","submission","clip_bbox","ndc_bbox","w_range","vertex_space","vertex_status","texture_hashes","fullscreen"});
        file.flush();
        core::diagnostic_log("LIVE photo_audit enabled file=%s tag=%s coverage=sampled_nonzero_offset interval_seconds=4 moved_only=1 uncapped=1\n",path.c_str(),this->tag.c_str());
    }
    ~Session(){try{flush();}catch(const std::exception& e){core::diagnostic_log("LIVE photo_audit flush_failed error=%s\n",e.what());}}
    void record(Key key,uint64_t frame,Sample sample) {
        auto [it,inserted]=entries.try_emplace(std::move(key));auto& e=it->second;
        if(inserted){e.sample=std::move(sample);e.sample_frame=frame;}
        ++e.draws;if(e.last_frame!=frame){++e.frames;e.last_frame=frame;}
    }
    void flush(bool force=true) {
        const auto now=std::chrono::steady_clock::now();
        if(!force && now-last_flush<std::chrono::seconds(3))return;
        for(auto& [k,e]:entries)if(e.draws) {
            const auto& s=e.sample;
            csv(file,{"2",tag,k.stage,hex(k.vs),hex(k.ps),k.reason,k.target,k.geometry,std::to_string(k.primitive),
                std::to_string(bool(k.depth&2)),std::to_string(bool(k.depth&4)),hex(k.depth),hex(k.blend_flags),numbers(k.blend),numbers(k.blend_factor),numbers(k.write_mask),
                k.classification,std::to_string(k.palette_partial),std::to_string(e.draws),std::to_string(e.frames),std::to_string(e.sample_frame),s.offset,s.constants,s.vs_suspects,s.ps_suspects,
                s.mv,s.mvp,s.p,s.scene_p,s.mv_affine,s.mvp_affine,s.p_affine,s.projection_source,s.decision,
                std::to_string(s.palette_total),std::to_string(s.palette_zero),std::to_string(s.palette_affine),std::to_string(s.palette_nonaffine),std::to_string(s.palette_remainder),
                std::to_string(s.first_nonaffine),s.first_nonaffine_matrix,s.palette_action,s.fetched_palette,s.target_handles,s.target_extent,s.vte,s.layout,s.site,s.submission,
                s.clip_bbox,s.ndc_bbox,s.w_range,s.vertex_space,s.vertex_status,s.texture_hashes,fullscreen_name(k.fullscreen)});
        }
        file.flush();if(!file)throw std::runtime_error("CORE_PHOTO_AUDIT write/flush failed; coverage incomplete");
        for(auto& [k,e]:entries)e.draws=e.frames=0;
        last_flush=now;
    }
};
}
