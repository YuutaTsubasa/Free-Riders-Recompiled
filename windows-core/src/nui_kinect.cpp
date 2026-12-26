// SPDX-License-Identifier: GPL-3.0-or-later
// The bridge between upstream's sensor module (src/kinect) and the title, after upstream nui_hooks.cpp (the user's
// project, GPL-3.0): skeleton frame 637-857, identity 1119-1160, image streams 403-610.
#include "nui_kinect.h"
#include "diagnostics.h"
#include "runtime.h"
#include "kinect_sensor.h"
#include "kinect_preview.h"
#include "pause_gesture.h"
#include "guest_services.h"
#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

namespace {
std::unique_ptr<sfr::KinectSensor> sensor;
std::once_flag started;
sfr::KinectFrame frame_now;
sfr::KinectPlayerSlots players;
uint32_t frame_number=0;
std::mutex identity_lock;
std::unordered_map<uint32_t,uint32_t> identities; // sensor tracking id -> enrollment
constexpr uint32_t guest=0xFFFFFFFEu, unidentified=0xFFFFFFFFu;
const auto started_at=std::chrono::steady_clock::now();
std::atomic<bool> tracking_now{false}, manual_now{false};
std::vector<uint32_t> seen_ids; // the bodies in view now (identity_lock)
std::atomic<uint64_t> hand_now{0}; // bit 63: someone in view; x, y in 1/16 px (hand_point)

void put_float(uint32_t address,float value) { core::store(address,std::bit_cast<uint32_t>(value),4); }
void put_vector(uint32_t address,const std::array<float,3>& v,float w) {
    for (uint32_t i=0;i<3;++i) put_float(address+4*i,v[i]);
    put_float(address+12,w);
}
}

bool core::kinect::wanted() {
    static const bool on=[] {
        for (const char* name:{"CORE_CAMERA","SFR_CAMERA"})
            if (const char* value=std::getenv(name)) return std::string_view(value)=="kinect";
        return false;
    }();
    return on;
}

bool core::kinect::active() {
    if (!wanted()) return false;
    std::call_once(started,[] {
        std::string why;
        sensor=sfr::KinectSensor::open_selected(sfr::kinect_selected_model(),&why);
        if (sensor) core::diagnostic_log("NATIVE_KINECT started=1 model=%s depth=%u colour=%u\n",sensor->model(),
                                         unsigned(sensor->has_depth_stream()),unsigned(sensor->has_colour_stream()));
        else core::diagnostic_log("NATIVE_KINECT started=0 reason=%s\n",why.c_str());
        if (sensor && !sensor->has_depth_stream())
            core::diagnostic_log("NATIVE_KINECT_DEPTH unavailable reason=%s\n",sensor->depth_failure().c_str());
    });
    return sensor!=nullptr;
}

// The menu's Kinect adjustment (upstream kinect_tuner.h, nui_hooks.cpp:241-285): the launcher's preview window over the
// game's sensor, opened where the title asks for the Kinect troubleshooter or Kinect Guide (guest_services.h).
namespace {
std::mutex tuner_lock;
std::unique_ptr<sfr::KinectPreviewWindow> tuner;
bool tuner_shown() {
    std::lock_guard guard(tuner_lock);
    return tuner && !tuner->closed();
}
bool open_tuner() {
    if (!sensor) return false;
    std::lock_guard guard(tuner_lock);
    if (tuner && !tuner->closed()) { tuner->raise(); return true; }
    tuner.reset();
    tuner=sfr::KinectPreviewWindow::open_over(*sensor);
    core::diagnostic_log("NUI_KINECT_TUNER opened=%u\n",unsigned(tuner!=nullptr));
    return tuner!=nullptr;
}
}

// A Kinect's people each charge their own Pause Gesture gauge (by tracking id): two players half holding it in turn do
// not add up to a pause, and someone the sensor loses starts again (upstream nui_hooks.cpp:113-138).
namespace {
std::unordered_map<uint32_t,sfr::PauseGesture> pause_gestures;
std::atomic<bool> pause_requested{false};
void watch_pause_gestures(const sfr::KinectFrame& frame,bool allowed) {
    if (!allowed) { pause_gestures.clear(); return; }
    std::erase_if(pause_gestures,[&](const auto& entry) {
        return std::none_of(frame.bodies.begin(),frame.bodies.end(),
                            [&](const sfr::KinectBody& body) { return body.tracking_id==entry.first; });
    });
    const auto now=std::chrono::steady_clock::now();
    bool fired=false;
    for (const sfr::KinectBody& body:frame.bodies) {
        auto& gesture=pause_gestures.try_emplace(body.tracking_id,sfr::PauseGesture::from_environment()).first->second;
        const bool posed=sfr::PauseGesture::in_pose(body.joints,body.joint_states) ||
                         sfr::PauseGesture::stop_sign(body.joints,body.hand_states,body.hand_tips,body.thumbs);
        fired|=gesture.update(posed,now);
    }
    if (fired) { pause_requested.store(true,std::memory_order_relaxed); core::diagnostic_log("NUI_PAUSE_GESTURE pause\n"); }
}
}
bool core::kinect::take_pause() { return pause_requested.exchange(false,std::memory_order_relaxed); }

bool core::kinect::write_skeleton(uint32_t frame,bool manual,bool pause_allowed) {
    if (!active()) return false;
    static const bool registered=(core::set_kinect_tuner(open_tuner,tuner_shown),true);
    (void)registered;
    // While the adjustment window is open the game is given one frame with every arm hanging down, then nothing new:
    // no cursor, no gesture, nobody leaving. The window sees the sensor throughout.
    const bool tuning=tuner_shown();
    static bool arms_given=false;
    if (!tuning) arms_given=false;
    bool received=false;
    if (tuning && arms_given) {
        static sfr::KinectFrame tuner_frame;
        if (sensor->next(tuner_frame)) { std::lock_guard guard(tuner_lock); if (tuner) tuner->show_frame(tuner_frame); }
    } else {
        received=sensor->next(frame_now);
        if (received) {
            { std::lock_guard guard(tuner_lock); if (tuner && !tuner->closed()) tuner->show_frame(frame_now); }
            if (tuning) { for (sfr::KinectBody& body:frame_now.bodies) sfr::kinect_arms_down(body); arms_given=true; }
        }
    }
    const bool expired=sfr::kinect_expire_frame(frame_now,std::chrono::steady_clock::now());
    if (received || expired) {
        // The title keeps two fully tracked bodies; the same two stay until they leave, in their sensor slots.
        players.retain(frame_now);
        ++frame_number;
    }
    // Every five seconds: what the sensor delivered, so a quiet sensor and a player out of view can be told apart.
    static uint32_t delivered=0, calls=0;
    static auto reported=std::chrono::steady_clock::now();
    delivered+=received; ++calls;
    if (const auto now=std::chrono::steady_clock::now(); now-reported>=std::chrono::seconds(5)) {
        core::diagnostic_log("NATIVE_KINECT_FRAMES received=%u calls=%u bodies=%zu tuning=%u\n",delivered,calls,
                             frame_now.bodies.size(),unsigned(tuning));
        delivered=calls=0; reported=now;
    }
    static size_t seen=~size_t(0);
    if (frame_now.bodies.size()!=seen) {
        seen=frame_now.bodies.size();
        core::diagnostic_log("NATIVE_KINECT_BODIES count=%zu frame=%u\n",seen,frame_number);
    }
    // Nobody in view: the pads' and the keyboard's emulated player instead, so the menus can be reached without
    // standing in front of the sensor (not upstream's: there an empty sensor is an empty frame).
    {
        std::lock_guard guard(identity_lock);
        seen_ids.clear();
        for (const sfr::KinectBody& body:frame_now.bodies) seen_ids.push_back(body.tracking_id);
        // The menu cursor straight from the joints of the signed-in player (else the first in view): sideways the
        // arm's direction from the shoulder, up and down the hand against the shoulder, in upstream's fit for a
        // shoulder at (0.18, 0.38) (docs/touch-cursor.md).
        const sfr::KinectBody* player=nullptr;
        for (const sfr::KinectBody& body:frame_now.bodies) {
            const auto known=identities.find(body.tracking_id);
            if (known!=identities.end() && known->second==0) { player=&body; break; }
            if (!player) player=&body;
        }
        if (player) {
            const auto& hand=player->joints[sfr::nui_joint::hand_right];
            const auto& shoulder=player->joints[sfr::nui_joint::shoulder_right];
            const float dx=hand[0]-shoulder[0], dy=hand[1]-shoulder[1], dz=hand[2]-shoulder[2];
            const float length=std::sqrt(dx*dx+dy*dy+dz*dz);
            const float cx=std::clamp(638.6f+865.4f*(length>0.01f ? dx/length : 0.0f),0.0f,1280.0f);
            const float cy=std::clamp(692.7f-1384.3f*(0.38f+dy),0.0f,708.0f);
            hand_now.store((uint64_t(1)<<63)|(uint64_t(std::lround(cx*16))<<24)|uint64_t(std::lround(cy*16)),std::memory_order_relaxed);
        } else hand_now.store(0,std::memory_order_relaxed);
    }
    // Anyone the sensor tracks may pause, as on the console, also while the pad is playing.
    watch_pause_gestures(frame_now,pause_allowed && !tuning);
    manual_now.store(manual,std::memory_order_relaxed);
    tracking_now.store(tuning || (!frame_now.bodies.empty() && !manual),std::memory_order_relaxed);
    static bool was_tracking=false;
    if (tracking_now.load()!=was_tracking) {
        was_tracking=tracking_now.load();
        core::diagnostic_log("NATIVE_KINECT_PLAYER source=%s bodies=%zu\n",was_tracking ? "kinect" : "pad",frame_now.bodies.size());
    }
    if (!tracking_now.load(std::memory_order_relaxed)) return false;
    const auto captured=std::chrono::duration_cast<std::chrono::milliseconds>(frame_now.captured_at-started_at).count();
    // Header: timestamp, frame number, floor 1 m below and gravity straight down unless the sensor saw them.
    for (uint32_t at=0;at<sfr::nui_skeleton_frame_size;at+=112) core::zero(frame+at,std::min(112u,sfr::nui_skeleton_frame_size-at)); // core::zero takes up to 128 bytes
    core::store(frame,uint64_t(std::max<int64_t>(0,captured)),8);
    core::store(frame+8,frame_number,4);
    put_vector(frame+16,{0.0f,1.0f,0.0f},1.0f);
    put_vector(frame+32,{0.0f,1.0f,0.0f},0.0f);
    const auto& plane=frame_now.floor_plane;
    if (plane[0]!=0.0f || plane[1]!=0.0f || plane[2]!=0.0f) {
        put_vector(frame+16,{plane[0],plane[1],plane[2]},plane[3]);
        const auto& g=frame_now.gravity;
        if (g[0]!=0.0f || g[1]!=0.0f || g[2]!=0.0f) put_vector(frame+32,g,0.0f);
    }
    std::lock_guard guard(identity_lock);
    sfr::kinect_prune_identities(frame_now,identities);
    // The profile is user 0; everyone else a user after it, in the sensor's order.
    uint32_t next_user=1;
    for (const sfr::KinectBody& body:frame_now.bodies) {
        if (body.sensor_index>=6) continue;
        const auto known=identities.find(body.tracking_id);
        const uint32_t enrollment=known==identities.end() ? unidentified : known->second;
        const uint32_t user=enrollment==0 ? 0u : std::min(next_user++,3u);
        const uint32_t data=frame+sfr::nui_skeleton_data_offset+body.sensor_index*sfr::nui_skeleton_data_size;
        core::store(data,sfr::nui_tracked,4);
        core::store(data+4,body.tracking_id,4);
        core::store(data+8,enrollment,4);
        core::store(data+12,user,4);
        put_vector(data+16,body.position,1.0f);
        for (uint32_t j=0;j<sfr::nui_joint_count;++j) {
            put_vector(data+32+j*16,body.joints[j],1.0f);
            core::store(data+352+j*4,std::min(body.joint_states[j],sfr::nui_tracked),4);
        }
    }
    return true;
}

bool core::kinect::tracking() { return tracking_now.load(std::memory_order_relaxed); }
bool core::kinect::manual() { return manual_now.load(std::memory_order_relaxed); }

bool core::kinect::hand_point(float& x,float& y) {
    const uint64_t v=hand_now.load(std::memory_order_relaxed);
    if (!(v>>63)) return false;
    x=float((v>>24)&0xFFFFFF)/16; y=float(v&0xFFFFFF)/16;
    return true;
}

bool core::kinect::stand_in(StandIn& out) {
    if (!sensor) return false;
    std::lock_guard guard(identity_lock);
    const sfr::KinectBody* chosen=nullptr;
    // The signed-in player first (enrollment 0), else the first body in view.
    for (const sfr::KinectBody& body:frame_now.bodies) {
        if (body.sensor_index>=6) continue;
        const auto known=identities.find(body.tracking_id);
        if (known!=identities.end() && known->second==0) { chosen=&body; break; }
        if (!chosen) chosen=&body;
    }
    // Nobody in view any more: the pad goes on as the last player the sensor saw, the one the title follows, so the
    // mouse and the pad keep a cursor after the player has stepped away (else the title waits for a new person).
    static StandIn last{};
    static bool have_last=false;
    if (!chosen) { if (have_last) out=last; return have_last; }
    const auto known=identities.find(chosen->tracking_id);
    out={chosen->tracking_id,chosen->sensor_index,known==identities.end() ? unidentified : known->second};
    last=out; have_last=true;
    return true;
}

bool core::kinect::sensor_id(uint32_t tracking_id) {
    if (!sensor) return false;
    std::lock_guard guard(identity_lock);
    return identities.count(tracking_id) || std::find(seen_ids.begin(),seen_ids.end(),tracking_id)!=seen_ids.end();
}

uint32_t core::kinect::identify(uint32_t tracking_id,bool has_profile) {
    std::lock_guard guard(identity_lock);
    // The signed-in profile is whoever is identified while nobody tracked holds it; everyone else is a guest.
    const bool profile=has_profile && std::none_of(identities.begin(),identities.end(),[&](const auto& entry) {
        return entry.first!=tracking_id && entry.second==0;
    });
    return identities[tracking_id]=profile ? 0u : guest;
}

// The Kinect's cameras, as the title's image stream object (vtable 821A8768, built by 82437F38) uses them: it opens a
// stream, then every fourth frame (82438578) asks NuiImageStreamGetNextFrame for a frame, copies the frame's texture
// (NUI_IMAGE_FRAME +20) into its own -- the depth coloured by player for the screen, the raw depth and player index
// into its buffer (+72) for the depth view's silhouettes (82439530), which steer the race -- and releases it.
namespace {
struct ImageStream {
    uint32_t type=0, resolution=0, width=0, height=0, bytes_per_pixel=0, format=0;
    uint32_t texture=0, frame=0;
    sfr::KinectImage image;
};
constexpr uint32_t image_stream_handle=0x4E554900u; // | type
ImageStream image_streams[2];
ImageStream* image_stream(uint32_t handle) {
    if ((handle&~1u)!=image_stream_handle) return nullptr;
    ImageStream& stream=image_streams[handle&1u];
    return stream.texture ? &stream : nullptr;
}
uint32_t call_guest8(PPCContext& ctx,uint8_t* base,void (*function)(PPCContext&,uint8_t*),std::initializer_list<uint32_t> arguments) {
    const PPCContext saved=ctx;
    PPCRegister* registers[]={&ctx.r3,&ctx.r4,&ctx.r5,&ctx.r6,&ctx.r7,&ctx.r8,&ctx.r9,&ctx.r10};
    size_t i=0;
    for (const uint32_t value:arguments) registers[i++]->u64=value;
    try { function(ctx,base); }
    catch (...) { ctx=saved; throw; }
    const uint32_t result=ctx.r3.u32;
    ctx=saved;
    return result;
}
}

// NuiImageStreamOpen(image type, resolution, frame flags, frame limit, next frame event, stream handle out).
PPC_FUNC(core_original_sub_82768C40);
PPC_FUNC(sub_82768C40) {
    const uint32_t type=ctx.r3.u32, resolution=ctx.r4.u32, handle=ctx.r8.u32;
    const bool ours=core::kinect::active() && handle && ((type==0 && resolution==1 && sensor->has_depth_stream()) ||
                                                          (type==1 && resolution==2 && sensor->has_colour_stream()));
    if (!ours) { core_original_sub_82768C40(ctx,base); return; }
    ImageStream& stream=image_streams[type];
    if (!stream.texture) {
        // The object's own formats and sizes (82437F38).
        stream.type=type; stream.resolution=resolution;
        stream.width=type==0 ? 320 : 640; stream.height=type==0 ? 240 : 480;
        stream.bytes_per_pixel=type==0 ? 2 : 4;
        stream.format=type==0 ? 0x28280044u : 0x28280086u;
        // The frame and its locked rect from the title's allocator, as the object's own memory is.
        const uint32_t heap=uint32_t(core::load(0x83E5160C,4));
        const PPCContext saved=ctx;
        ctx.r3.u64=heap; ctx.r4.u64=64; ctx.r5.u64=16;
        try { core::call_indirect(ctx,base,uint32_t(core::load(uint32_t(core::load(heap,4))+16,4))); }
        catch (...) { ctx=saved; throw; }
        stream.frame=ctx.r3.u32;
        ctx=saved;
        stream.texture=stream.frame ? call_guest8(ctx,base,sub_824F3EA0,{stream.width,stream.height,1,1,0,stream.format,1,3}) : 0;
        if (stream.frame) core::zero(stream.frame,64);
    }
    if (stream.texture) { core::store(handle,image_stream_handle|type,4); ctx.r3.u64=0; }
    else ctx.r3.u64=0x8007000Eu;
    core::diagnostic_log("NUI_IMAGE_STREAM_OPEN type=%u resolution=%u result=0x%08X texture=0x%08X backend=kinect\n",
                         type,resolution,ctx.r3.u32,stream.texture);
}

// NuiImageStreamGetNextFrame(stream, wait ms, frame out): the sensor's newest image in the stream's texture, as the
// console's would be (big-endian: 16-bit depth and player index; colour as X8R8G8B8).
PPC_FUNC(core_original_sub_82767148);
PPC_FUNC(sub_82767148) {
    ImageStream* stream=image_stream(ctx.r3.u32);
    if (!stream) { core_original_sub_82767148(ctx,base); return; }
    const uint32_t out=ctx.r5.u32;
    if (!out) { ctx.r3.u64=0x80004003u; return; }
    const auto kind=stream->type==0 ? sfr::KinectImageKind::depth_and_player : sfr::KinectImageKind::colour;
    if (!sensor->game_image(kind,stream->image) || stream->image.width!=stream->width ||
        stream->image.height!=stream->height || stream->image.bytes_per_pixel!=stream->bytes_per_pixel) {
        ctx.r3.u64=0x83010001u; // E_NUI_FRAME_NO_DATA: the title tries again later
        return;
    }
    const uint32_t rect=stream->frame+32; // D3DLOCKED_RECT: pitch, bits
    call_guest8(ctx,base,sub_824F3CF0,{stream->texture,0,rect,0,0});
    const uint32_t pitch=uint32_t(core::load(rect,4)), bits=uint32_t(core::load(rect+4,4));
    if (bits && pitch>=stream->width*stream->bytes_per_pixel) {
        const uint8_t* pixel=stream->image.pixels.data();
        for (uint32_t y=0;y<stream->height;++y) {
            const uint32_t row=bits+y*pitch;
            if (stream->type==0)
                for (uint32_t x=0;x<stream->width;++x,pixel+=2) core::store(row+x*2,uint16_t(pixel[0]|pixel[1]<<8),2);
            else
                for (uint32_t x=0;x<stream->width;++x,pixel+=4)
                    core::store(row+x*4,0xFF000000u|uint32_t(pixel[2])<<16|uint32_t(pixel[1])<<8|pixel[0],4);
        }
    }
    call_guest8(ctx,base,sub_824F22A0,{stream->texture,0});
    // NUI_IMAGE_FRAME: time stamp, frame number, type, resolution, texture.
    const uint64_t ms=uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
    core::store(stream->frame,ms,8);
    core::store(stream->frame+8,uint32_t(stream->image.number),4);
    core::store(stream->frame+12,stream->type,4);
    core::store(stream->frame+16,stream->resolution,4);
    core::store(stream->frame+20,stream->texture,4);
    core::store(out,stream->frame,4);
    static uint32_t described=0;
    if (described++<4) core::diagnostic_log("NUI_IMAGE_FRAME type=%u number=%llu pitch=%u bits=0x%08X\n",stream->type,
                                            (unsigned long long)stream->image.number,pitch,bits);
    ctx.r3.u64=0;
}

// Texture LockRect(texture, level, locked rect, rect, flags). With D3DLOCK_READONLY (0x10) the console answers with the
// texture's cached physical view, which is not mapped here: the stream object's reads (its frame and 8243EF28's camera
// copy) lock without the flag, the same memory where it is mapped. Nothing did this before the streams opened.
PPC_FUNC(core_original_sub_824F3CF0);
PPC_FUNC(sub_824F3CF0) {
    if ((ctx.r7.u32&0x10) && core::kinect::wanted()) ctx.r7.u64&=~uint64_t(0x10);
    core_original_sub_824F3CF0(ctx,base);
}

// NuiImageStreamReleaseFrame(stream, frame): the stream keeps its frame.
PPC_FUNC(core_original_sub_82767458);
PPC_FUNC(sub_82767458) {
    if (!image_stream(ctx.r3.u32)) { core_original_sub_82767458(ctx,base); return; }
    ctx.r3.u64=0;
}
