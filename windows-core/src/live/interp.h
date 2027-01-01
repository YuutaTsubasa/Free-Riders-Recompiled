// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// S5B-P1 real-time interpolation: frame tracking, constant-override re-submission, fallback policy and present pacing.
// No D3D here: the live Device and the unit tests share this code.
#include "commands.h"
#include "interp_adapt.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace core::live::interp {
constexpr uint32_t shadow_size=0x5E8C,vs_base=1920,ps_base=6016,fetch_base=1152,fetch_size=768,index_word=12612;
constexpr uint32_t vs_word=12872,ps_word=12868,ring_pc=0x824F52D0,ring_lr=0x8280F2A8;
// CORE_LIVE_INTERP: "off"/"0"/"" -> 0, "2" -> 2 (120 Hz), "3" -> 3 (180 Hz). "vrr" is reserved (not in P1).
// CORE_LIVE_INTERP / live_interp: "on" (the default of a game) or "off". Any nonzero mode on a live device means by display time.
inline constexpr uint32_t live_on=2;
uint32_t parse_mode(std::string_view);

// ---------------------------------------------------------------- matrices
using M4=std::array<std::array<double,4>,4>;
M4 ident();
M4 mul(const M4&,const M4&);
bool inv(const M4&,M4&);
M4 lerp(const M4&,const M4&,double);
M4 load(const float* bank,uint32_t reg,uint32_t rows,uint32_t cols=4);
void store(float* bank,uint32_t reg,uint32_t rows,const M4&,uint32_t cols=4);
bool affine(const M4&);
struct Rot {double angle=0,ax=0,ay=1,az=0;};
bool rotation(const M4&,Rot&);
M4 rot_matrix(const Rot&,double t);
struct Delta {bool valid=false;Rot rot;double tx=0,ty=0,tz=0;};
Delta decompose(const M4&);
M4 power(const Delta&,double t);
double tlen(const Delta&);
struct Limits {double max_angle=60*3.14159265358979/180,max_trans=20,bone_angle=30*3.14159265358979/180,bone_trans=0.35,
    bone_step_factor=4,bone_step_floor=0.5;};
inline constexpr Limits limits{};
enum class Res {same,rigid,lerp,reject};
Res interp_affine(const M4& a,const M4& b,double t,M4& out,Delta* used=nullptr);

// ---------------------------------------------------------------- constant tables and rules
enum class Rule:uint8_t {keep,mv,normal,proj,bones,bone_normals,dir,texmat,scalar};
Rule rule_for(std::string_view);
struct ConstEntry {std::string name;uint32_t reg=0,count=0,off=0;Rule rule=Rule::keep;}; // count clamped to the 256-register bank
struct Table {std::vector<ConstEntry> entries;uint32_t floats=0;const ConstEntry* find(Rule) const;const ConstEntry* find(std::string_view) const;};
Table parse_table(std::span<const std::byte> container);
enum Mask:uint32_t {no_bones=1,no_dirs=2,no_texmat=4,mvp_lerp=8,naive=16,no_projection_blend=32,
    bones_v1=64,      // V1 bone-outlier rule (absolute 0.35-unit threshold)
    no_take_next=128, // V1 behaviour: UP/HUD/billboard and ring draws keep frame N data
    no_fallback=256};
struct Counters {std::map<std::string,uint64_t> c;void add(const char* k,uint64_t n=1){c[k]+=n;}};
struct FrameCtx {bool pa_valid=false,pb_valid=false;M4 pa=ident(),pb=ident();Delta camera;size_t camera_n=0;};
// Blends one draw toward its paired draw. Banks are 1024 floats (256 vec4); out banks arrive pre-filled with A.
void blend_draw(const Table* vt,const Table* pt,const float* avs,const float* aps,const float* bvs,const float* bps,
    const FrameCtx&,double t,uint32_t mask,float* ovs,float* ops,Counters*);
// Draws whose data is CPU-written every frame (UP, ring effects): out banks arrive pre-filled with B; only the
// camera is moved back by (1-t) so the geometry of N+1 is shown from the interpolated viewpoint.
void take_next_draw(const Table* vt,const FrameCtx&,double t,float* ovs,Counters*);

// ---------------------------------------------------------------- frame records
struct DrawRec {
    capture::payload::Draw draw{};
    uint32_t dev=0,vs=0,ps=0,vs_off=0,ps_off=0;
    uint64_t ib=~0ull;
    int32_t extra=-1;              // Frame::extras index for take-next candidates
    bool tables=false;             // both constant snapshots present
    bool next_candidate() const {return draw.up_draw || (draw.site.pc==ring_pc && draw.site.lr==ring_lr);}
};
using Inputs=std::map<uint32_t,std::vector<std::byte>>;
struct Extra {std::array<std::byte,fetch_size> fetch{};std::array<std::byte,4> index{};Inputs inputs;};
struct ClearRec {uint32_t flags{},color{},stencil{},native_targets{},foreign_targets{};float depth{};Rect clip{};std::vector<Rect> rects;
    Clear view() const {return {flags,color,stencil,native_targets,foreign_targets,depth,clip,rects};}};
struct Entry {bool is_clear=false;std::vector<capture::Command> commands;std::vector<std::byte> bytes;ClearRec clear;};
struct CameraStep {bool valid=false;Delta d;size_t votes=0;double angle_deg() const {return d.rot.angle*57.29577951308232;}};
struct Summary {
    bool has_prev=false,resized=false;
    double pair_rate=0;            // fraction of the previous frame's draws paired in this frame (before max_jump rejects)
    size_t pair_rejected=0,pair_reordered=0; // B5: pairs dropped by max_jump / pairs that differ from the order pairing
    CameraStep cam;                // previous -> this frame (static-geometry delta)
    bool p_valid=false,prev_p_valid=false;double p11=0,prev_p11=0;
};
struct Frame {
    uint64_t id=0;
    std::array<std::byte,shadow_size> start{};uint32_t start_dev=0;Inputs start_inputs;
    std::vector<Entry> entries;std::vector<DrawRec> draws;std::vector<float> pool;std::vector<Extra> extras;
    bool resized=false;
    M4 projection=ident();size_t projection_votes=0;
    std::vector<int> pair_from_prev;    // previous-frame draw -> draw of this frame
    Summary summary;
};
struct Key {uint32_t pc,lr,vs,ps,prim,count,up_draw;uint64_t ib;bool operator==(const Key&) const=default;};
struct KeyHash {size_t operator()(const Key&) const;};
Key key(const DrawRec&);
// V1 pairing: the k-th draw of a key in a pairs with the k-th draw of that key in b.
std::vector<int> pair_draws(const Frame& a,const Frame& b);
// B5 pairing (CORE_LIVE_INTERP_PAIR): position=true pairs draws that share a key by nearest on-screen origin (the
// projected origin of the draw's MVP, or of its MV through the frame projection, plus its three unit-axis tips)
// instead of by occurrence order, so a draw that appears or disappears no longer shifts every later same-key draw
// onto its neighbour (menu icon ring, its light trail, COM labels). Equal positions keep the order pairing.
// max_jump>0 (default off: in fast camera swings it also dropped legitimate pairs) additionally unpairs (draw keeps
// N's constants) any ambiguous pair whose on-screen origin moves more than max_jump NDC units (2 = screen width).
// equal_ratio: a group with the same count in both frames is re-paired only when the position pairing costs less
// than equal_ratio x the order pairing (0 = never).
struct PairOptions {bool position=true;double max_jump=0;double equal_ratio=0;size_t max_group=256;};
PairOptions pair_options_from_env(); // CORE_LIVE_INTERP_PAIR=0 (order) | 1 (position, default); CORE_LIVE_INTERP_PAIR_MAX_JUMP (NDC, 0 = off);
                                     // CORE_LIVE_INTERP_PAIR_EQUAL_RATIO (0..1)
struct PairStats {size_t paired=0,rejected=0,reordered=0;};
// Screen position of a draw's origin (NDC); false when the draw has no usable MVP/MV.
bool draw_origin(const class Tracker&,const Frame&,const DrawRec&,double& x,double& y);
std::vector<int> pair_draws(const class Tracker&,const Frame& a,const Frame& b,const PairOptions&,PairStats* stats=nullptr);

class Tracker {
public:
    // keep_stream=false (live P2): only shadow, tables and per-draw constant snapshots; no re-submittable stream.
    explicit Tracker(size_t history=3,bool keep_stream=true):keep_(std::max<size_t>(history,2)),keep_stream_(keep_stream) {begin();}
    void pair_options(const PairOptions& o) {pair_=o;}
    const PairOptions& pair_options() const {return pair_;}
    // Real frames only (adaptive interpolation): the shadow stays current, but no per-draw snapshots, projection or
    // pairing. Change it only between frames; a light frame has no draws, so blending restarts two frames later.
    void light(bool enabled) {light_=enabled;}
    void record(std::span<const capture::Command>,std::span<const std::byte>);
    void clear(const Clear&);
    void resize() {cur_->resized=true;}
    const Frame& end_frame(uint64_t id);
    const Frame* get(uint64_t id) const;
    const Frame* latest() const {return history_.empty()?nullptr:history_.back().get();}
    const Frame* before(const Frame&) const;
    const Table* table(uint32_t object) const {auto i=tables_.find(object);return i==tables_.end()?nullptr:&i->second;}
    const float* values(const Frame& f,const DrawRec& d,bool ps) const {return f.pool.data()+(ps?d.ps_off:d.vs_off);}
    // Full shadow + pending inputs at "now" (end of the latest frame), as one device batch.
    void restore_current(Entry& out) const {restore(shadow_,dev_,inputs_,out);}
    static void restore(const std::array<std::byte,shadow_size>&,uint32_t dev,const Inputs&,Entry& out);
private:
    std::array<std::byte,shadow_size> shadow_{};uint32_t dev_=0;Inputs inputs_;
    std::unordered_map<uint32_t,Table> tables_;
    std::deque<std::unique_ptr<Frame>> history_;std::unique_ptr<Frame> cur_;size_t keep_;bool keep_stream_,light_=false;PairOptions pair_;
    void begin();
    void snapshot(const capture::payload::Draw&);
};
// Frame projection (mode of MVP*MV^-1) and camera (largest cluster of identical MV deltas).
std::pair<M4,size_t> frame_projection(const Tracker&,const Frame&);
CameraStep camera_delta(const Tracker&,const Frame& a,const Frame& b,const std::vector<int>& pairs);
FrameCtx context(const Tracker&,const Frame& a,const Frame& b,const std::vector<int>& pairs);
// Expands a compact constant snapshot into a 1024-float bank (declared ranges only).
void expand(const Table&,const float* values,float* bank);

struct PlanStats {uint64_t draws=0,overridden=0,taken=0,unpaired=0,no_table=0;};
// Re-submission of frame a blended toward b at t: restore a's start shadow, then a's stream with per-draw
// constant overrides (and, for take-next draws, b's constants, fetch constants, inputs and draw). The caller
// appends Tracker::restore_current afterwards.
void build(const Tracker&,const Frame& a,const Frame& b,const std::vector<int>& pairs,const FrameCtx&,double t,uint32_t mask,
    std::vector<Entry>& out,Counters*,PlanStats*);

// S5B-P2: writes frame a's constants blended toward b at t straight into a's recorded constant buffers (256 vec4 of
// little-endian floats per stage, as RawDraw uploads them). Only entries with a blend rule are written; take-next is
// not possible this way (always off). Returns the number of draws written.
struct ConstTarget {std::byte* vs=nullptr;std::byte* ps=nullptr;};
size_t patch_constants(const Tracker&,const Frame& a,const Frame& b,const std::vector<int>& pairs,const FrameCtx&,double t,uint32_t mask,
    std::span<const ConstTarget> targets,unsigned workers);

// ---------------------------------------------------------------- fallback policy
struct Thresholds {
    double min_pair_rate=0.95;     // V1: cut had 0.82-0.91, ordinary frames >= 0.97
    double max_rot_accel_deg=2.5;  // V1 fov_swing: pitch 2.6 -> 6.0 deg/frame; corners steady 0.55-0.62
    double max_trans_accel=1.0,max_trans_accel_rel=0.5; // fov_recover 1.6/frame steady (2x normal) stays below
    double max_proj_accel=0.05;    // P11 step-ratio change; fov_swing +12% -> 0%, fov_fast +10%/+10.5% (steady)
    double max_cut_deg=30,max_cut_trans=20;
    size_t min_votes=20;           // camera cluster size needed to trust the camera checks
};
enum class Reason:uint8_t {blend,no_previous,resized,pairing,camera_cut,camera_accel,fov_accel,not_racing,count};
const char* reason_name(Reason);
// a = summary of frame N (its step from N-1), b = summary of frame N+1 (its step from N).
Reason decide(const Summary& a,const Summary& b,const Thresholds& th={});
// S5B-P3 live decision: blend only between two frames that both ran during a race (menus=true: diagnosis override),
// then the fallback policy (fallback=false: always blend when allowed). A paused endpoint always rejects the pair.
Reason decide_live(const Summary& a,const Summary& b,bool racing_a,bool racing_b,bool menus,bool fallback,bool paused=false,const Thresholds& th={});


// ---------------------------------------------------------------- adaptive interpolation
}
