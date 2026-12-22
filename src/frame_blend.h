#pragma once
// Interpolated race frames, step 2: the blend math and the fallback policy
// (docs/frame-interpolation.md). Ported from knuckleslee's core (PR #467,
// windows-core/src/live/interp.*, GPL-3.0-or-later like this project):
// how each named shader constant of a draw is blended between frame N and
// N+1, how a draw that cannot be paired is moved back to the blended camera,
// and when a pair of frames is shown as real frames only. Pure code; nothing
// calls it from the game yet.
#include "frame_pairing.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace sfr::interp {
// ---------------------------------------------------------------- matrices
// Row-major 4x4 in double; a constant bank stores matrix rows as float4
// registers.
using M4 = std::array<std::array<double, 4>, 4>;
M4 identity();
M4 multiply(const M4& a, const M4& b);
bool invert(const M4& m, M4& out);
M4 lerp(const M4& a, const M4& b, double t);
// rows registers from register first of a 256-register (1024-float) bank;
// columns past cols are the identity's.
M4 load(const float* bank, uint32_t first, uint32_t rows, uint32_t cols = 4);
void store(float* bank, uint32_t first, uint32_t rows, const M4& m, uint32_t cols = 4);
bool affine(const M4& m);
struct Rotation { double angle = 0, ax = 0, ay = 1, az = 0; };
// The rotation of d's upper 3x3, or false when it is not one (scaled, sheared).
bool rotation(const M4& d, Rotation& out);
M4 rotation_matrix(const Rotation& r, double t);
// A rigid step: rotation then translation.
struct Step { bool valid = false; Rotation rotation; double tx = 0, ty = 0, tz = 0; };
Step decompose(const M4& d);
M4 power(const Step& step, double t);  // the step taken t of the way
double translation_length(const Step& step);
struct Limits {
    double max_angle = 60 * 3.14159265358979 / 180, max_translation = 20;
    double bone_angle = 30 * 3.14159265358979 / 180, bone_translation = 0.35;
    double bone_step_factor = 4, bone_step_floor = 0.5;
};
inline constexpr Limits limits{};
enum class Result { same, rigid, lerp, reject };
// a moved t of the way to b: rigidly when b = step * a for a rigid step
// within the limits, linearly when the step is not rigid, not at all (a)
// when the step is too large.
Result interpolate_affine(const M4& a, const M4& b, double t, M4& out, Step* used = nullptr);

// ---------------------------------------------------------------- blending
enum Mask : uint32_t {
    no_bones = 1, no_directions = 2, no_texture_matrix = 4, projection_lerp = 8, naive = 16,
    no_projection_blend = 32,
    bones_v1 = 64,  // his first bone-outlier rule (absolute 0.35-unit threshold)
};
struct Counters {
    std::map<std::string, uint64_t> counts;
    void add(const char* name, uint64_t n = 1) { counts[name] += n; }
};
// The frame's projection (pa, pb) and camera step from N to N+1, when known.
struct FrameContext {
    bool pa_valid = false, pb_valid = false;
    M4 pa = identity(), pb = identity();
    Step camera;
    size_t camera_votes = 0;
};
using Constants = std::vector<Constant>;
// Blends one draw toward its pair: banks are 256 float4 registers; the out
// banks arrive holding frame N's values. Only constants with a rule change.
void blend_draw(const Constants* vertex, const Constants* pixel, const float* a_vertex, const float* a_pixel,
                const float* b_vertex, const float* b_pixel, const FrameContext& context, double t, uint32_t mask,
                float* out_vertex, float* out_pixel, Counters* counters);
// A draw the game writes anew every frame (UP draws, ring effects): the out
// bank holds frame N+1's values, and only the camera is moved back to the
// blended viewpoint.
void take_next_draw(const Constants* vertex, const FrameContext& context, double t, float* out_vertex,
                    Counters* counters);

// ---------------------------------------------------------------- fallback policy
struct CameraStep {
    bool valid = false;
    Step step;
    size_t votes = 0;
    double angle_degrees() const { return step.rotation.angle * 57.29577951308232; }
};
// A frame's step from the frame before.
struct Summary {
    bool has_previous = false, resized = false;
    double pair_rate = 0;
    CameraStep camera;
    bool projection_valid = false, previous_projection_valid = false;
    double p11 = 0, previous_p11 = 0;  // the projection's [1][1] (vertical zoom)
};
struct Thresholds {
    double min_pair_rate = 0.95;              // his: a cut had 0.82-0.91, ordinary frames >= 0.97
    double max_rotation_acceleration = 2.5;   // degrees a frame
    double max_translation_acceleration = 1.0, max_translation_acceleration_relative = 0.5;
    double max_projection_acceleration = 0.05;  // change of the p11 step ratio
    double max_cut_degrees = 30, max_cut_translation = 20;
    size_t min_votes = 20;  // draws agreeing on the camera step before it is trusted
};
enum class Reason : uint8_t { blend, no_previous, resized, pairing, camera_cut, camera_acceleration, zoom_acceleration, not_racing, count };
const char* reason_name(Reason reason);
// a: frame N's summary (its step from N-1), b: frame N+1's (its step from N).
Reason decide(const Summary& a, const Summary& b, const Thresholds& thresholds = {});
// Blend only between two race frames neither of which is paused (menus:
// a diagnostic override), then the policy (fallback=false: always blend).
Reason decide_live(const Summary& a, const Summary& b, bool racing_a, bool racing_b, bool menus, bool fallback,
                   bool paused = false, const Thresholds& thresholds = {});

// The value most of these matrices share, quantized to q, and how many do
// (his frame projection and camera step: the largest cluster wins).
std::pair<M4, size_t> most_common(const std::vector<M4>& matrices, double q);
// The frame's projection: the most common MVP * MV^-1 of its draws (his
// frame_projection), and how many draws share it.
std::pair<M4, size_t> frame_projection(std::span<const DrawMatrices> draws);
// The camera's step from a to b: the most common MV_b * MV_a^-1 of the
// paired draws (his camera_delta).
CameraStep camera_step(std::span<const DrawMatrices> a, std::span<const DrawMatrices> b, std::span<const int> pairs);
}
