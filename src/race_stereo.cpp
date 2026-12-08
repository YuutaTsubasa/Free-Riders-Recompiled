#include "race_stereo.h"

#include "avatar_state.h"
#include "diagnostic_hooks.h"
#include "guest_graphics.h"
#include "native_presentation.h"
#include "ppc_recomp_shared.h"
#include "stereo_view.h"

#include <array>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>

// The race's stereo test view (Issue #460): each eye of a race frame drawn
// as a whole frame of its own, its post effects and HUD included, and the
// two shown side by side, each squeezed into its half (left eye left), for
// looking at without a headset (cross or parallel viewing) before a VR
// runtime is added.
//
// How the title draws a frame: its task manager (824A00C8, hooked in
// race_task_hooks.cpp) runs the 3D drawing (phase key 4, each task's method
// 12), then the full-frame passes (phase key 8: the post chain, the
// composite and the HUD). For N views the 3D phase goes round once per view:
// the layout manager's callback after each round (8222B940) switches the
// view with 8222B6F8 (the viewport from the layout's entry for it, the
// camera's projection for the scene graph) and the lights (82214698). A
// two-player race draws its 3D twice a frame like this. Here a one-view race
// draws the left eye's 3D and full-frame passes, its frame is kept aside
// (NativePresentation::keep_left_eye), then the right eye's 3D and the
// frame's own full-frame passes run as usual, and the present shows both.
// For each eye:
//   - the camera's eye (+432) and target (+448) move by half the separation
//     along the view's right; its matrices are made again by its update
//     (824B0018) with its controller ([+496]) set aside, so the controller
//     does not step (that is the update the title runs once a frame);
//   - then what a two-player view switch does, for the whole frame:
//     8222B6F8(layout, 0, force) sets the viewport and the projection, the
//     camera table's vt+8 gives the renderer the camera's view and
//     projection, and 82214698 the lights;
//   - the HUD is drawn once, in the right eye's full-frame passes, into a
//     layer of its own (hud_kind, NativePresentation::begin_hud_layer); the
//     left eye's passes leave the HUD's tasks out, so its counters,
//     readouts and animations step once a frame. The present lays the layer
//     over both eyes, moved sideways (SFR_TEST_STEREO_HUD_DEPTH) so that it
//     stands at that distance instead of at infinity.
// The view count (+152), the current view (+164) and the current camera
// ([cameras+28]) stay as they are: the race camera's controller and other
// logic read the count. After the right eye's full-frame passes the camera
// and the layout entry are put back byte for byte and the view state is set
// from them again, so the next frame's logic sees the camera the title
// made. Menus, two-player races and anything not drawn stay as they are.
//
// SFR_TEST_FIRST_PERSON=1 moves the camera to the rider's head the same way
// (only while drawing; the logic keeps the title's camera), with or without
// stereo.

PPC_FUNC(sub_8222B6F8);
PPC_FUNC(sub_82214698);
PPC_FUNC(sub_824B0018);

namespace sfr::race_stereo {
namespace {
constexpr uint32_t race_flag = 0x83E52F8C;
constexpr uint32_t scene_services = 0x83E516A0;
constexpr uint32_t layout_manager = 0x83E52F5C;
constexpr uint32_t light_manager = 0x83E52F68;
constexpr uint32_t racer_team = 0x83E52FDC;
constexpr uint32_t camera_update = 0x824B0018;
// The camera's fields this file reads or writes (see stereo_view.h): it is
// put back whole, 0x2C0 bytes, as far as the viewport's last float.
constexpr uint32_t camera_size = 0x2C0;
constexpr uint32_t camera_view = 32, camera_projection = 224, camera_eye = 432, camera_target = 448, camera_up = 464,
                   camera_aspect = 492, camera_controller = 496;
constexpr uint32_t layout_entry_size = 28;
// The first-person eye: above the racer's position (at its feet) and ahead,
// out of the rider's own head (metres).
constexpr float head_height = 1.5f, head_ahead = 0.5f;

bool flag(const char* name) {
    const char* t = std::getenv(name);
    return t && *t == '1';
}
bool stereo_on() {
    static const bool on = flag("SFR_TEST_STEREO");
    return on;
}
bool first_person_on() {
    static const bool on = flag("SFR_TEST_FIRST_PERSON");
    return on;
}
float separation() {
    static const float value = stereo::parse_separation(std::getenv("SFR_TEST_STEREO_SEPARATION"));
    return value;
}
// SFR_TEST_STEREO_LOG=1 (testing): the camera and the chosen racer every
// 300 stereo frames, as STEREO_VIEW lines.
bool log_on() {
    static const bool on = flag("SFR_TEST_STEREO_LOG");
    return on;
}
// SFR_TEST_STEREO_HUD_DEPTH: how far away the HUD stands (stereo_view.h).
float hud_depth() {
    static const float value = stereo::parse_hud_depth(std::getenv("SFR_TEST_STEREO_HUD_DEPTH"));
    return value;
}

float load_float(uint32_t address) { return std::bit_cast<float>(active_memory->load<uint32_t>(address)); }
void store_float(uint32_t address, float value) { active_memory->store<uint32_t>(address, std::bit_cast<uint32_t>(value)); }
stereo::Vec3 load_vec(uint32_t address) { return {load_float(address), load_float(address + 4), load_float(address + 8)}; }
void store_vec(uint32_t address, stereo::Vec3 v) {
    store_float(address, v.x);
    store_float(address + 4, v.y);
    store_float(address + 8, v.z);
}

struct Frame {
    bool active = false;
    uint32_t layout = 0, entry = 0, camera = 0, cameras = 0;
    std::array<uint8_t, camera_size> camera_bytes{};
    std::array<uint8_t, layout_entry_size> entry_bytes{};
    uint32_t width = 0, height = 0;
    float aspect = 0, projection_x = 0;
    stereo::Vec3 eye, target, up, right;
    int passes = 1;
};
Frame frame;
uint32_t stereo_frames = 0;
bool hud_begun = false;  // this frame's HUD layer was begun (begin_hud)

// The racer the camera follows: the local player's, the first entrant of the
// race's list (avatar_state.h: 8228B310 marks the first local_count entrants
// as local; a computer controller can drive it in autopilot, so the control
// type does not tell). Without that list, the racer nearest the camera's
// target. 0 when the race has fewer than two racers: the World Grand Prix's
// story scenes and loading already raise the race flag with one racer made
// (twelve once the race is set up).
uint32_t followed_racer(stereo::Vec3 target) {
    auto& memory = *active_memory;
    const uint32_t team = memory.readable(racer_team, 4) ? memory.load<uint32_t>(racer_team) : 0;
    if (!team || !memory.readable(team + 36, 8)) return 0;
    const uint32_t begin = memory.load<uint32_t>(team + 36), end = memory.load<uint32_t>(team + 40);
    if (end <= begin + 4 || end - begin > 64 * 4) return 0;
    if (const auto local = avatar_state_detail::local_racers(memory); local && local->populated_count >= 2) {
        const uint32_t racer = memory.load<uint32_t>(local->begin);
        if (racer && memory.readable(racer, 0x200)) return racer;
    }
    uint32_t best = 0;
    float best_distance = 0;
    for (uint32_t slot = begin; slot < end; slot += 4) {
        const uint32_t racer = memory.load<uint32_t>(slot);
        if (!racer || !memory.readable(racer, 0x200)) continue;
        const float distance = stereo::length(load_vec(racer + 0x120) - target);
        if (!best || distance < best_distance) best = racer, best_distance = distance;
    }
    return best;
}

void log_view(uint32_t racer) {
    char text[1024];
    int n = std::snprintf(text, sizeof text,
                          "STEREO_VIEW frame=%u camera=0x%x eye=%.3f,%.3f,%.3f target=%.3f,%.3f,%.3f up=%.3f,%.3f,%.3f "
                          "right=%.3f,%.3f,%.3f aspect=%.4f fov=%.4f near=%.4f far=%.1f view=%u+%u racer=0x%x rows=",
                          stereo_frames, frame.camera, frame.eye.x, frame.eye.y, frame.eye.z, frame.target.x,
                          frame.target.y, frame.target.z, frame.up.x, frame.up.y, frame.up.z, frame.right.x,
                          frame.right.y, frame.right.z, frame.aspect, load_float(frame.camera + 480),
                          load_float(frame.camera + 484), load_float(frame.camera + 488), 0u, frame.width, racer);
    if (racer)
        for (uint32_t offset = 0xC0; offset < 0x130 && n > 0 && n < int(sizeof text) - 16; offset += 4)
            n += std::snprintf(text + n, sizeof text - n, "%.3f,", load_float(racer + offset));
    const uint32_t table = active_memory->load<uint32_t>(frame.cameras);
    std::cerr << text << " cameras_vtable=0x" << std::hex << table << " vt8=0x" << active_memory->load<uint32_t>(table + 8)
              << " camera_vtable=0x" << active_memory->load<uint32_t>(frame.camera) << " entry=" << std::dec;
    for (uint32_t offset = 0; offset < layout_entry_size; offset += 4)
        std::cerr << active_memory->load<uint32_t>(frame.entry + offset) << ',';
    std::cerr << " proj=";
    for (uint32_t offset = 224; offset < 288; offset += 4) std::cerr << load_float(frame.camera + offset) << ',';
    std::cerr << " proj_ptr=0x" << std::hex << active_memory->load<uint32_t>(frame.camera + 416) << std::dec << '\n';
}

// The first-person pose: at the head of the racer the camera follows (its
// position +0x120; the title's units are metres: the chase camera stands
// about 3.5 behind and 1.9 above it), looking the way the title's chase
// camera looks (it follows the board's heading). The racer's own rotation is
// not used: where it is kept was not found (+0xD0 and +0xE0 stay at the
// identity quaternion while it turns).
bool first_person_pose(stereo::Pose& pose) {
    const uint32_t racer = followed_racer(frame.target);
    if (!racer) return false;
    const stereo::Vec3 forward = frame.target - frame.eye;
    if (stereo::length(forward) < 1e-3f) return false;
    pose = stereo::head_pose(load_vec(racer + 0x120), forward, frame.up, head_height, head_ahead);
    return true;
}

// The camera's matrices again from its fields, as its update does, without
// stepping its controller.
void remake_camera(PPCContext& ctx, uint8_t* base) {
    auto& memory = *active_memory;
    const uint32_t controller = memory.load<uint32_t>(frame.camera + camera_controller);
    memory.store<uint32_t>(frame.camera + camera_controller, 0);
    ctx.r3.u64 = frame.camera;
    sub_824B0018(ctx, base);
    memory.store<uint32_t>(frame.camera + camera_controller, controller);
}

// The view's layout entry: x, y, width, height (the frame's height).
void set_entry(uint32_t x, uint32_t width) {
    auto& memory = *active_memory;
    memory.store<uint32_t>(frame.entry, x);
    memory.store<uint32_t>(frame.entry + 4, 0);
    memory.store<uint32_t>(frame.entry + 8, width);
    memory.store<uint32_t>(frame.entry + 12, frame.height);
}

// What a two-player view switch does for view 0, forced (8222B6F8 leaves a
// one-view layout alone), and the lights for it.
void select_view(PPCContext& ctx, uint8_t* base) {
    ctx.r3.u64 = frame.layout;
    ctx.r4.u64 = 0;
    ctx.r5.u64 = 1;
    sub_8222B6F8(ctx, base);
    // The camera table's vt+8 (824B1800): hands the current camera's view
    // (+32) and projection ([+416]) to the renderer ([82211440()+60] vt+20),
    // as the title does after switching views.
    ctx.r3.u64 = frame.cameras;
    sfr::call_indirect(ctx, base, active_memory->load<uint32_t>(active_memory->load<uint32_t>(frame.cameras) + 8));
    ctx.r3.u64 = active_memory->load<uint32_t>(light_manager);
    sub_82214698(ctx, base);
}
}

bool enabled() { return stereo_on() || first_person_on(); }

namespace {
bool start(PPCContext& ctx, uint8_t* base);
}

bool begin(PPCContext& ctx, uint8_t* base) {
    const bool active = start(ctx, base);
    // With SFR_TEST_STEREO_LOG=1, each change between drawn as the title
    // draws it and drawn here, with the present.
    static bool was = false;
    if (log_on() && active != was) {
        std::cerr << "STEREO_ACTIVE " << active << " present=" << present_count.load(std::memory_order_relaxed) << '\n';
        was = active;
    }
    return active;
}

namespace {
bool start(PPCContext& ctx, uint8_t* base) {
    frame.active = false;
    if (!enabled() || !active_memory) return false;
    auto& memory = *active_memory;
    if (!memory.load<uint32_t>(race_flag)) return false;
    const uint32_t layout = memory.load<uint32_t>(layout_manager);
    const uint32_t scene = memory.load<uint32_t>(scene_services);
    if (!layout || !scene || memory.load<uint32_t>(layout + 152) != 1 || memory.load<uint32_t>(layout + 164) != 0)
        return false;
    const uint32_t cameras = memory.load<uint32_t>(scene + 116);
    if (!cameras || memory.load<uint32_t>(cameras + 28) != 0) return false;
    const uint32_t list = memory.load<uint32_t>(cameras + 8);
    const uint32_t camera = list ? memory.load<uint32_t>(list) : 0;
    const uint32_t entry = memory.load<uint32_t>(layout + 148);
    if (!camera || !entry || !memory.readable(camera, camera_size) || !memory.readable(entry, layout_entry_size)) return false;
    if (!active_guest_graphics || !active_guest_graphics->created()) return false;
    // Only the race itself, with its racers (followed_racer): the race flag
    // is up already on the World Grand Prix's story scenes and loading, and
    // one run drawing a story scene twice stopped on a heap block freed with
    // a broken header (82497DF8, guest 0x01000000).
    // SFR_TEST_STEREO_ANY_SCENE=1 (testing) lifts this, to look at that stop again.
    static const bool any_scene = flag("SFR_TEST_STEREO_ANY_SCENE");
    if (!any_scene && !followed_racer(load_vec(camera + camera_target))) return false;
    const uint32_t vtable = memory.load<uint32_t>(camera);
    if (memory.load<uint32_t>(vtable + 4) != camera_update) {
        static bool told = false;
        if (!told) std::cerr << "STEREO_VIEW unknown camera vtable=0x" << std::hex << vtable << std::dec << ": drawn as it is\n";
        told = true;
        return false;
    }
    frame.layout = layout;
    frame.entry = entry;
    frame.camera = camera;
    frame.cameras = cameras;
    std::memcpy(frame.camera_bytes.data(), base + camera, camera_size);
    std::memcpy(frame.entry_bytes.data(), base + entry, layout_entry_size);
    // A one-view race sets no viewport of its own (8222B6F8 leaves a
    // one-view layout alone; its entry says 880, the layout the console
    // scales to 16:9): it draws into the whole frame, whose viewport its
    // render target set. Each eye is drawn into that whole frame too.
    frame.width = active_guest_graphics->presentation().width();
    frame.height = active_guest_graphics->presentation().height();
    if (frame.width < 2 || !frame.height) return false;
    frame.aspect = load_float(camera + camera_aspect);
    frame.projection_x = load_float(camera + camera_projection);
    frame.eye = load_vec(camera + camera_eye);
    frame.target = load_vec(camera + camera_target);
    frame.up = load_vec(camera + camera_up);
    float view[16];
    for (int i = 0; i < 16; ++i) view[i] = load_float(camera + camera_view + 4 * i);
    frame.right = stereo::view_right(view);
    if (first_person_on()) {
        stereo::Pose pose;
        if (first_person_pose(pose)) {
            frame.eye = pose.eye;
            frame.target = pose.target;
            frame.up = pose.up;
            // The right of the view made from the pose (whichever hand the
            // title's look-at is), then the camera as it was.
            store_vec(camera + camera_eye, frame.eye);
            store_vec(camera + camera_target, frame.target);
            store_vec(camera + camera_up, frame.up);
            remake_camera(ctx, base);
            for (int i = 0; i < 16; ++i) view[i] = load_float(camera + camera_view + 4 * i);
            frame.right = stereo::view_right(view);
            std::memcpy(base + camera, frame.camera_bytes.data(), camera_size);
        }
    }
    frame.passes = stereo_on() ? stereo::eye_count : 1;
    if (log_on() && stereo_frames % 300 == 0) log_view(followed_racer(load_vec(camera + camera_target)));
    ++stereo_frames;
    frame.active = true;
    return true;
}
}

int passes() { return frame.active ? frame.passes : 1; }

void pass(PPCContext& ctx, uint8_t* base, int index) {
    if (!frame.active) return;
    auto& memory = *active_memory;
    std::memcpy(base + frame.camera, frame.camera_bytes.data(), camera_size);
    stereo::Vec3 offset{};
    if (frame.passes == stereo::eye_count) offset = stereo::eye_offset(frame.right, separation(), index);
    set_entry(0, frame.width);
    store_vec(frame.camera + camera_eye, frame.eye + offset);
    store_vec(frame.camera + camera_target, frame.target + offset);
    store_vec(frame.camera + camera_up, frame.up);
    remake_camera(ctx, base);
    select_view(ctx, base);
}

void end(PPCContext& ctx, uint8_t* base) {
    if (!frame.active) return;
    // The camera as the title left it, the view state from it again, and the
    // whole frame's viewport, as the title's one-view drawing has it; then
    // the layout entry as it was.
    std::memcpy(base + frame.camera, frame.camera_bytes.data(), camera_size);
    set_entry(0, frame.width);
    select_view(ctx, base);
    std::memcpy(base + frame.entry, frame.entry_bytes.data(), layout_entry_size);
    // What the main loop draws after the task manager until the present (the
    // Kinect player figure, one draw a frame) is drawn once too: it goes on
    // into the HUD layer when there is one (the present hook stops that).
    active_guest_graphics->set_hud_layer(frame.passes == stereo::eye_count && hud_begun);
    hud_begun = false;
    frame.active = false;
}

bool stereo_frame() { return frame.active && frame.passes == stereo::eye_count; }

void keep_left_eye() {
    if (stereo_frame()) active_guest_graphics->presentation().keep_left_eye();
}

// The full-frame passes' kinds that draw the HUD: in a race (World Grand
// Prix, Dolphin Resort) every one of their draws goes onto the back buffer
// and none samples a resolved picture (SFR_TEST_TASK_TIMES' TASK_KEY8_DRAWS):
// 821A61F4 (about 110-130 draws a frame), 8219FB3C (14), 821A8844 (45 when
// it shows) and 821A737C (1). The other two, 821A8998 and 821A8A38 (the
// post chain and the composite), sample the resolved frame and stay per eye.
bool hud_kind(uint32_t task_kind) {
    return task_kind == 0x821A61F4u || task_kind == 0x8219FB3Cu || task_kind == 0x821A8844u || task_kind == 0x821A737Cu;
}

void begin_hud() {
    if (!stereo_frame()) return;
    hud_begun = true;
    // The left eye's half gets +shift, the right eye's -shift (stereo_view.h).
    active_guest_graphics->presentation().begin_hud_layer(
        stereo::hud_shift(frame.projection_x, separation(), hud_depth(), 0));
}

void hud_task(bool running) {
    if (stereo_frame()) active_guest_graphics->set_hud_layer(running);
}

namespace {
std::atomic<bool> ui_held{false};
}
void hold_ui(bool on) { ui_held.store(on, std::memory_order_relaxed); }
bool holding_ui() { return ui_held.load(std::memory_order_relaxed); }
}
