#pragma once
// Interpolated race frames, step 1: how well a race frame's draws pair with
// the frame before (docs/frame-interpolation.md). knuckleslee's core (PR #467,
// windows-core/src/live/interp.*) shows races at the display's refresh rate
// by drawing images between two game frames: it pairs each draw of a frame
// with the same draw of the next one and blends their shader constants,
// chosen by the constants' names. This part changes nothing on screen. With
// SFR_INTERP_PAIRING=1 it logs how many draws pair and how many carry a
// constant it knows how to blend, so the next steps start from numbers.
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace sfr::interp {
// How a named shader constant is blended (his rule_for, interp.cpp).
enum class Rule : uint8_t { keep, model_view, normal, projection, bones, bone_normals, direction, texture_matrix, scalar };
Rule rule_for(std::string_view name);
inline constexpr uint16_t rule_bit(Rule rule) { return uint16_t(1u << unsigned(rule)); }

// A float4 constant the shader's constant table names.
struct Constant {
    std::string name;
    uint16_t first = 0, count = 0;  // registers, within the stage's 256
    Rule rule = Rule::keep;
};
// The float4 constants of a shader container's table, or nothing when the
// table cannot be read.
std::optional<std::vector<Constant>> shader_constants(std::span<const uint8_t> container);
// rule_bit of each rule the constants use.
uint16_t rule_mask(const std::vector<Constant>& constants);

// The race proper (his race_state.h): race R=[0x83E52F8C], its controller
// C=[R+80] in state C+8 = 10 (countdown) or 11 (running), and not paused (the
// pause owner C+2088, whose byte +123 is set while held). Loading, results
// and anything unreadable are not running. Read(address, width) returns a
// checked big-endian value or nothing.
template<class Read> bool race_running(Read read) {
    const auto pointer = [](std::optional<uint32_t> p) { return p && *p && !(*p & 3); };
    const auto race = read(0x83E52F8Cull, 4u);
    if (!pointer(race)) return false;
    const auto controller = read(uint64_t(*race) + 80, 4u);
    if (!pointer(controller)) return false;
    const auto state = read(uint64_t(*controller) + 8, 4u);
    if (!state || (*state != 10 && *state != 11)) return false;
    const auto pause = read(uint64_t(*controller) + 2088, 4u);
    if (!pause) return false;
    if (!*pause) return true;
    const auto held = read(uint64_t(*pause) + 123, 1u);
    return held && *held == 0;
}

// What makes two draws "the same draw" in consecutive frames: the call site
// (draw function and its caller), both shaders, the primitive, the count and,
// for an indexed draw, where its indices start.
struct DrawKey {
    uint32_t function = 0, caller = 0, vertex_shader = 0, pixel_shader = 0, primitive = 0, count = 0;
    uint64_t source = 0;
    bool operator==(const DrawKey&) const = default;
};
struct DrawKeyHash { size_t operator()(const DrawKey&) const noexcept; };
// For each draw of a, the index of its pair in b or -1: the k-th draw of a
// key in a pairs with the k-th draw of that key in b (his order pairing).
std::vector<int> pair_draws(std::span<const DrawKey> a, std::span<const DrawKey> b);

// Collects a frame's draws and, at each present of the race proper, how
// many of the frame before found a pair; reports a summary every window
// race frames.
// A draw's model-view and model-view-projection matrices (row-major), when
// its vertex shader names them: step 2 decides from them, per race frame,
// whether the frame would be blended (frame_blend.h).
struct DrawMatrices {
    bool model_view = false, projection = false;
    std::array<float, 16> mv{}, mvp{};
};
// Where a shader's model-view and projection constants are (first register,
// rows), or -1 (frame_blend's rules: a model-view of 3 or 4 rows, a 4-row
// projection).
struct MatrixRegisters {
    int16_t model_view = -1, model_view_rows = 0, projection = -1;
};
MatrixRegisters matrix_registers(const std::vector<Constant>& constants);
// The matrices of a draw from its big-endian float4 vertex constants.
DrawMatrices draw_matrices(const MatrixRegisters& registers, std::span<const uint8_t> vertex_constants);

class FramePairing {
public:
    explicit FramePairing(uint32_t window = 600) : window_(window ? window : 1) {}
    // rules: rule_mask of the draw's vertex shader.
    void draw(const DrawKey& key, uint16_t rules, const DrawMatrices& matrices = {});
    // Ends the frame. racing: the frame was the race proper.
    void present(bool racing, std::ostream& log);
    struct Window {
        uint32_t frames = 0, pairs_measured = 0, below_95 = 0;
        uint64_t draws = 0, paired = 0, previous = 0, with_view = 0, with_bones = 0;
        double lowest = 1.0;
        // decide()'s verdict for each race frame after the first (Reason).
        std::array<uint32_t, 8> reasons{};
    };
    const Window& window() const { return totals_; }
private:
    uint32_t window_;
    std::vector<DrawKey> previous_, current_;
    std::vector<DrawMatrices> previous_matrices_, current_matrices_;
    // The previous frame's summary for decide(), as frame_blend's Summary.
    struct Step;
    std::shared_ptr<Step> previous_step_;
    bool previous_racing_ = false;
    uint64_t current_view_ = 0, current_bones_ = 0;
    Window totals_{};
    // SFR_INTERP_PAIRING=2: the call sites (function, caller) of the draws
    // that found no pair, most first.
    std::unordered_map<uint64_t, uint64_t> unpaired_sites_;
};

// SFR_INTERP_PAIRING=1 (or 2, which also names where unpaired draws come from).
bool pairing_enabled();
bool pairing_sites();
}
