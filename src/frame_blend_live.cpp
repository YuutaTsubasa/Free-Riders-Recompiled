// Step 7 of docs/frame-interpolation.md; the patching follows knuckleslee's
// interp::patch_constants (PR #467, windows-core/src/live/interp.cpp).
#include "frame_blend_live.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace sfr::interp {
namespace {
float be_float(std::span<const uint8_t> bank, size_t at) {
    const uint32_t word = uint32_t(bank[at]) << 24 | uint32_t(bank[at + 1]) << 16 | uint32_t(bank[at + 2]) << 8 | bank[at + 3];
    float value;
    std::memcpy(&value, &word, 4);
    return value;
}
bool blended(const Constant& c) { return c.rule != Rule::keep && c.count && uint32_t(c.first) + c.count <= 256; }
// The values of a table's constants with a rule, in table order.
uint32_t copy_values(std::vector<float>& values, const std::vector<Constant>& table, std::span<const uint8_t> bank) {
    const auto at = uint32_t(values.size());
    for (const auto& c : table) {
        if (!blended(c)) continue;
        for (uint32_t i = 4u * c.first; i < 4u * (c.first + c.count); ++i) values.push_back(be_float(bank, size_t(i) * 4));
    }
    return at;
}
// Back into a 256-register bank (his expand); the rest is not read.
void expand(const std::vector<Constant>& table, const float* values, float* bank) {
    for (const auto& c : table) {
        if (!blended(c)) continue;
        const size_t n = size_t(c.count) * 4;
        std::memcpy(bank + 4u * c.first, values, n * sizeof(float));
        values += n;
    }
}
void write(const std::vector<Constant>& table, const float* bank, uint8_t* target) {
    for (const auto& c : table)
        if (blended(c)) std::memcpy(target + 16u * c.first, bank + 4u * c.first, 16u * c.count);
}
}

void add_draw(LiveFrame& frame, const DrawKey& key, ConstantTable vertex, ConstantTable pixel,
              const MatrixRegisters& registers, std::span<const uint8_t> vertex_bank,
              std::span<const uint8_t> pixel_bank, uint8_t* vertex_target, uint8_t* pixel_target) {
    LiveDraw draw;
    DrawMatrices matrices;
    if (vertex && vertex_bank.size() >= 4096) {
        draw.vertex = std::move(vertex);
        draw.vertex_values = copy_values(frame.values, *draw.vertex, vertex_bank);
        draw.vertex_target = vertex_target;
        matrices = draw_matrices(registers, vertex_bank);
        if (pixel && pixel_bank.size() >= 4096) {
            draw.pixel = std::move(pixel);
            draw.pixel_values = copy_values(frame.values, *draw.pixel, pixel_bank);
            draw.pixel_target = pixel_target;
        }
    }
    frame.keys.push_back(key);
    frame.matrices.push_back(matrices);
    frame.draws.push_back(std::move(draw));
}

std::vector<int> summarize(const LiveFrame* a, LiveFrame& b) {
    auto& s = b.summary;
    s = {};
    const auto [projection, votes] = frame_projection(b.matrices);
    b.projection = projection;
    b.projection_valid = votes > 0;
    s.projection_valid = b.projection_valid;
    s.p11 = projection[1][1];
    if (!a) return {};
    s.previous_projection_valid = a->projection_valid;
    s.previous_p11 = a->projection[1][1];
    if (a->keys.empty()) return std::vector<int>();
    auto pairs = pair_draws(a->keys, b.keys);
    const auto paired = std::count_if(pairs.begin(), pairs.end(), [](int p) { return p >= 0; });
    s.has_previous = true;
    s.pair_rate = double(paired) / double(a->keys.size());
    s.camera = camera_step(a->matrices, b.matrices, pairs);
    return pairs;
}

FrameContext context(const LiveFrame& a, const LiveFrame& b) {
    FrameContext c;
    c.pa = a.projection;
    c.pa_valid = a.projection_valid;
    c.pb = b.projection;
    c.pb_valid = b.projection_valid;
    if (b.summary.camera.valid) {
        c.camera = b.summary.camera.step;
        c.camera_votes = b.summary.camera.votes;
    }
    return c;
}

Reason live_reason(const LiveFrame* a, const LiveFrame& b) {
    if (!a) return b.racing ? Reason::no_previous : Reason::not_racing;
    return decide_live(a->summary, b.summary, a->racing, b.racing, false, true);
}

size_t patch(const LiveFrame& a, const LiveFrame& b, std::span<const int> pairs, const FrameContext& context,
             double t, uint32_t mask) {
    mask &= ~uint32_t(naive);
    std::vector<float> scratch(6 * 1024);
    float *avs = scratch.data(), *aps = avs + 1024, *bvs = aps + 1024, *bps = bvs + 1024, *ovs = bps + 1024,
          *ops = ovs + 1024;
    size_t written = 0;
    for (size_t i = 0; i < a.draws.size() && i < pairs.size(); ++i) {
        const auto& A = a.draws[i];
        if (pairs[i] < 0 || size_t(pairs[i]) >= b.draws.size() || !A.vertex || !A.vertex_target) continue;
        const auto& B = b.draws[size_t(pairs[i])];
        // A pair has the same shaders (the key holds them), and so the same tables.
        if (B.vertex != A.vertex || B.pixel != A.pixel) continue;
        expand(*A.vertex, a.values.data() + A.vertex_values, avs);
        expand(*A.vertex, b.values.data() + B.vertex_values, bvs);
        std::memcpy(ovs, avs, 1024 * sizeof(float));
        const bool pixel = A.pixel && A.pixel_target;
        if (pixel) {
            expand(*A.pixel, a.values.data() + A.pixel_values, aps);
            expand(*A.pixel, b.values.data() + B.pixel_values, bps);
            std::memcpy(ops, aps, 1024 * sizeof(float));
        }
        blend_draw(A.vertex.get(), pixel ? A.pixel.get() : nullptr, avs, aps, bvs, bps, context, t, mask, ovs, ops,
                   nullptr);
        write(*A.vertex, ovs, A.vertex_target);
        if (pixel) write(*A.pixel, ops, A.pixel_target);
        ++written;
    }
    return written;
}

bool blend_enabled() {
    static const bool enabled = [] {
        // SFR_INTERP_PRESENT (the launcher's Smooth motion) shows them.
        const char* setting = std::getenv("SFR_INTERP_BLEND");
        const char* present = std::getenv("SFR_INTERP_PRESENT");
        return (setting && *setting == '1') || (present && *present == '1');
    }();
    return enabled;
}
}
