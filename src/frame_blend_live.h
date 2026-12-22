#pragma once
// Interpolated race frames, step 7 (docs/frame-interpolation.md): the race
// frame kept by SFR_INTERP_KEEP runs again with its shader constants blended
// toward the next frame. knuckleslee's live core (PR #467, device.cpp and
// interp.cpp's patch_constants) writes the blended constants straight into
// the constant buffers the kept command list reads; this is that, on the
// renderer's upload ring. Each draw of a race frame is noted as it is drawn:
// what pairs it with the next frame's draws (frame_pairing.h), its shaders'
// named constants, the values of those that have a blend rule, and where in
// the ring its constants are. Pure code; native_presentation.cpp drives it.
#include "frame_blend.h"
#include <memory>
#include <span>

namespace sfr::interp {
using ConstantTable = std::shared_ptr<const std::vector<Constant>>;

struct LiveDraw {
    ConstantTable vertex, pixel;  // null: nothing of the draw is blended
    // Where the values of the constants with a rule start in LiveFrame::values.
    uint32_t vertex_values = 0, pixel_values = 0;
    // The draw's constants as the kept list reads them: 256 float4 registers
    // of little-endian floats a stage (the upload ring). Null: not written.
    uint8_t* vertex_target = nullptr;
    uint8_t* pixel_target = nullptr;
};

struct LiveFrame {
    bool racing = false;
    uint64_t number = 0;                   // the present's, for names
    std::vector<DrawKey> keys;             // one a draw, in draw order
    std::vector<DrawMatrices> matrices;    // one a draw
    std::vector<LiveDraw> draws;           // one a draw
    std::vector<float> values;
    Summary summary;                       // its step from the frame before (summarize)
    M4 projection = identity();
    bool projection_valid = false;
    size_t size() const { return draws.size(); }
};

// Notes a draw. Banks: the device's 256 float4 registers a stage, big-endian
// words; only the constants with a rule are copied. A draw without tables or
// banks is noted too, so the draws keep their order, and is never written.
void add_draw(LiveFrame& frame, const DrawKey& key, ConstantTable vertex, ConstantTable pixel,
              const MatrixRegisters& registers, std::span<const uint8_t> vertex_bank,
              std::span<const uint8_t> pixel_bank, uint8_t* vertex_target, uint8_t* pixel_target);

// Pairs b's draws with a's (a: the frame just before b, or null) and fills
// b's summary and projection (decide's input). Returns, for each draw of a,
// its pair in b or -1.
std::vector<int> summarize(const LiveFrame* a, LiveFrame& b);
// The frame context blend_draw needs for a toward b (his interp::context).
FrameContext context(const LiveFrame& a, const LiveFrame& b);

// Whether the kept frame a runs blended toward b, or the real frames are
// shown alone (his decide_live with the fallback on, menus off).
Reason live_reason(const LiveFrame* a, const LiveFrame& b);

// Writes a's constants blended toward b at t into a's targets: only paired
// draws, and in them only the constants with a rule (his patch_constants;
// take-next is not possible this way: a draw the game writes anew each frame
// keeps its frame-N data). Returns the number of draws written.
size_t patch(const LiveFrame& a, const LiveFrame& b, std::span<const int> pairs, const FrameContext& context,
             double t, uint32_t mask = 0);

// The run'th of runs images between two frames, evenly spaced.
inline double blend_t(uint32_t run, uint32_t runs) { return double(run + 1) / double(runs + 1); }

// SFR_INTERP_BLEND=1 (with SFR_INTERP_KEEP), or SFR_INTERP_PRESENT=1: the kept
// frame's runs are blended.
bool blend_enabled();
}
