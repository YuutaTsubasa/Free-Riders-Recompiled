#pragma once
// Photo mode: while a one-player race is paused, a free camera looks at the
// stopped race with the HUD and the pause menu hidden, and the screenshot key
// (screenshot.h) saves the picture. Ported from knuckleslee's photo mode
// (PR #467, GPL-3.0: windows-core/src/live/photo_mode.h for the camera and its
// controls, photo_probe.h for the constant patch), docs/photo-mode.md.
//
// The camera is not the game's: each draw's shader constants are changed on
// their way to the GPU, the way his core does. The game's camera stays where
// the race stopped; a draw's model-view and projection are moved by an offset
// in that camera's own axes (dx, dy, dz, then yaw, pitch and roll in degrees).
// Nothing is written to guest memory. Pure code; guest_graphics_hooks.cpp
// drives it.
#include "frame_blend.h"
#include "frame_pairing.h"
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace sfr::photo {
using interp::M4;

// The launcher's "Photo mode" switch (SFR_PHOTO_MODE=1). Off: nothing here
// runs, and shaders read no constant tables for it.
bool enabled();

// Controls as a pad gives them: sticks -1..1 past the dead zone (his 8000 of
// 32767), triggers 0..1, roll -1 (left), 0 or +1 (right).
struct Controls {
    double lx = 0, ly = 0, rx = 0, ry = 0, down = 0, up = 0;
    int roll = 0;
};
double stick(int16_t value);

// His orientation(): yaw about y, then pitch about x, then roll about z.
M4 orientation(double yaw, double pitch, double roll);

// His Camera (without the orbit and the field-of-view change): v is the
// offset from the game's camera, in its axes.
struct Camera {
    std::array<double, 6> v{};  // dx, dy, dz, yaw, pitch, roll
    unsigned speed = 1;         // speeds[]: 2, 10 or 40 units a second
    void reset() { v = {}; }
    void rotate(double yaw, double pitch);
    // The left stick moves along the free camera's own axes, the triggers
    // along the game camera's up; the right stick turns (60 degrees a second,
    // 20 at the slow speed) and the shoulders roll.
    void move(const Controls& controls, double seconds);
};
inline constexpr double speeds[] = {2, 10, 40};
inline constexpr const char* speed_names[] = {"slow", "medium", "fast"};

// The matrices a draw's constants are moved by (his Offset): back is the
// inverse of the free camera in the game camera's view space, rotation the
// same without translation, forward the camera itself.
struct Offset {
    bool zero = true;
    M4 back = interp::identity(), rotation = interp::identity(), forward = interp::identity();
};
Offset offset(const std::array<double, 6>& v);

// Where a shader's named constants are (his Shader, photo_probe.h), from its
// constant table. hash: XXH64 of the shader container, for the shadow
// projectors he verified by shader.
struct Slot {
    uint16_t first = 0, count = 0;
};
struct Slots {
    Slot mv, mvp, projection, normal, bones, bone_normals, shadow_projector;
    std::array<Slot, 3> dirs{};  // g_olsSunDir, u_LightSource[3], g_hlGroundUp
};
Slots slots(const std::vector<interp::Constant>& constants, uint64_t hash);
// Drops the slots the shader never reads (his Shader::use): a table may
// name a palette or a matrix a variant of the shader leaves alone.
void keep_used(Slots& slots, std::span<const Slot> used);

// The scene's perspective projection, from the last draw that showed it
// (cleared each frame).
struct Scene {
    M4 projection = interp::identity(), inverse = interp::identity();
    bool valid = false;
    bool set(const M4& p);
};

// What patch did with a draw's vertex constants.
enum class Result {
    moved,         // the draw now looks through the free camera
    screen_space,  // an orthographic (2D) draw: left as it is
    own_camera,    // an MVP alone that is not the scene's projection: a 3D
                   // menu drawn by a camera of its own (the pause ring)
    unknown,       // no matrices this knows how to move: left as it is
};
// His patch (photo_probe.h), without the field-of-view part. bank: the
// draw's 256 float4 vertex constants, host floats, changed in place.
// Row registers and column vectors: MVP = P * MV. A skinned draw's palette
// already holds MV, so its bones move, not its MVP.
Result patch(const Slots& slots, const Offset& offset, float* bank, Scene& scene);
// The light directions only (a pixel shader's), rotated with the camera.
unsigned patch_dirs(const Slots& slots, const Offset& offset, float* bank);

// A race paused by its own pause menu (his race_state.h with paused=true):
// race R=[0x83E52F8C], its controller C=[R+80] in state C+8 = 10 or 11, and
// the pause owner [C+2088] held (its byte +123 set). The same addresses as
// interp::race_running (frame_pairing.h), which is that race not paused.
template<class Read> bool race_paused(Read read) {
    const auto pointer = [](std::optional<uint32_t> p) { return p && *p && !(*p & 3); };
    const auto race = read(0x83E52F8Cull, 4u);
    if (!pointer(race)) return false;
    const auto controller = read(uint64_t(*race) + 80, 4u);
    if (!pointer(controller)) return false;
    const auto state = read(uint64_t(*controller) + 8, 4u);
    if (!state || (*state != 10 && *state != 11)) return false;
    const auto pause = read(uint64_t(*controller) + 2088, 4u);
    if (!pointer(pause)) return false;
    const auto held = read(uint64_t(*pause) + 123, 1u);
    return held && *held != 0;
}

// XXH64 (the shader hashes his core keys by).
uint64_t xxh64(std::span<const uint8_t> bytes, uint64_t seed = 0);

// What the player holds this present (the caller reads pads and keys).
struct Input {
    bool enter = false;  // the photo key
    bool exit = false;   // B, Escape (or the photo key while in photo mode)
    bool reset = false, speed = false, shot = false, hints = false;
    bool anything = false;  // any button or key at all, for the hold after leaving
    Controls controls;
};
// What a step did.
struct Step {
    bool entered = false, exited = false, refused = false, shot = false, reset = false, speed = false, hints = false;
};

// His Mode::filter, cut down: the key enters only while the race is paused
// by its menu (and the caller says it is a one-player race); B, Escape or
// the key leave, and so does the race leaving its pause. While active, and
// after leaving until everything is let go (his Quarantine), the game reads
// no input. Each action takes a fresh press.
class Mode {
public:
    Step step(const Input& input, bool paused, double seconds);
    bool active() const { return active_; }
    // The game's input is held: in photo mode, or just out of it with a
    // button or key still down (B would close the pause menu).
    bool holding() const { return active_ || releasing_; }
    const Camera& camera() const { return camera_; }

private:
    bool active_ = false, releasing_ = false;
    Input last_{};
    Camera camera_;
};
}
