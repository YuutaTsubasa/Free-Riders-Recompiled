// Step 7 (docs/frame-interpolation.md): a race frame's draws noted as they
// are drawn, paired with the next frame's, and their constants blended into
// where the kept list reads them.
#include "frame_blend_live.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

using namespace sfr::interp;

namespace {
int failures = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)
bool approx(double a, double b, double eps = 1e-4) { return std::abs(a - b) <= eps; }

struct Bank {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(4096, 0);
    void set(uint32_t reg, uint32_t c, float value) {
        uint32_t word;
        std::memcpy(&word, &value, 4);
        const size_t at = (size_t(reg) * 4 + c) * 4;
        bytes[at] = uint8_t(word >> 24); bytes[at + 1] = uint8_t(word >> 16);
        bytes[at + 2] = uint8_t(word >> 8); bytes[at + 3] = uint8_t(word);
    }
    void matrix(uint32_t first, const M4& m) {
        for (uint32_t r = 0; r < 4; ++r)
            for (uint32_t c = 0; c < 4; ++c) set(first + r, c, float(m[r][c]));
    }
};
// The ring as the kept list reads it: little-endian floats.
struct Target {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(4096, 0xCD);
    float at(uint32_t reg, uint32_t c) const {
        float value;
        std::memcpy(&value, &bytes[(size_t(reg) * 4 + c) * 4], 4);
        return value;
    }
    bool untouched(uint32_t reg) const {
        for (size_t i = size_t(reg) * 16; i < size_t(reg) * 16 + 16; ++i)
            if (bytes[i] != 0xCD) return false;
        return true;
    }
};

M4 translate(double x, double y, double z) {
    M4 m = identity();
    m[0][3] = x; m[1][3] = y; m[2][3] = z;
    return m;
}
M4 rot_y(double radians) {
    Rotation r;
    r.angle = radians; r.ax = 0; r.ay = 1; r.az = 0;
    return rotation_matrix(r, 1);
}
M4 perspective() {
    M4 p = identity();
    p[2][2] = -1.001; p[2][3] = -0.2; p[3][2] = -1; p[3][3] = 0;
    return p;
}

const ConstantTable vertex_table = std::make_shared<const std::vector<Constant>>(std::vector<Constant>{
    {"u_ModelViewMatrix", 0, 4, Rule::model_view},
    {"u_ModelViewProjectionMatrix", 4, 4, Rule::projection},
    {"g_Color", 8, 1, Rule::keep}});
const ConstantTable pixel_table = std::make_shared<const std::vector<Constant>>(std::vector<Constant>{
    {"u_TexBaseAlpha", 0, 1, Rule::scalar}});
const MatrixRegisters registers = matrix_registers(*vertex_table);

DrawKey key(uint32_t site) { return {site, 0x82000000u, 0x1000, 0x2000, 4, 36, 0}; }

// A draw of a model at mv, as the game would set it.
void draw(LiveFrame& frame, uint32_t site, const M4& mv, float color, float alpha, Target* vt = nullptr,
          Target* pt = nullptr) {
    Bank v, p;
    v.matrix(0, mv);
    v.matrix(4, multiply(perspective(), mv));
    v.set(8, 0, color);
    p.set(0, 0, alpha);
    add_draw(frame, key(site), vertex_table, pixel_table, registers, v.bytes, p.bytes,
             vt ? vt->bytes.data() : nullptr, pt ? pt->bytes.data() : nullptr);
}

void patching() {
    LiveFrame a, b;
    a.racing = b.racing = true;
    Target moved_v, moved_p, gone_v, gone_p;
    draw(a, 1, translate(0, 0, -10), 1, 0, &moved_v, &moved_p);
    draw(a, 2, translate(5, 0, -10), 1, 0, &gone_v, &gone_p);  // not drawn in b
    draw(b, 1, translate(2, 0, -10), 5, 1);
    draw(b, 3, translate(9, 0, -10), 1, 1);
    CHECK(a.size() == 2 && b.size() == 2);
    summarize(nullptr, a);
    const auto pairs = summarize(&a, b);
    CHECK(pairs.size() == 2 && pairs[0] == 0 && pairs[1] == -1);
    CHECK(b.summary.has_previous && approx(b.summary.pair_rate, 0.5));
    const auto c = context(a, b);
    CHECK(c.pa_valid && c.pb_valid);
    CHECK(patch(a, b, pairs, c, 0.5) == 1);
    // Halfway: the model-view's translation, its projection with it, the scalar.
    CHECK(approx(moved_v.at(0, 3), 1));
    CHECK(approx(moved_v.at(2, 3), -10));
    CHECK(approx(moved_v.at(4, 3), 1));
    CHECK(approx(moved_p.at(0, 0), 0.5));
    // A constant without a rule is not written (the ring keeps frame N's),
    // nor is a draw without a pair.
    CHECK(moved_v.untouched(8));
    for (uint32_t r = 0; r < 9; ++r) CHECK(gone_v.untouched(r));
    CHECK(gone_p.untouched(0));
    // Another t starts again from the two frames, not from what was written.
    CHECK(patch(a, b, pairs, c, 0.25) == 1);
    CHECK(approx(moved_v.at(0, 3), 0.5));
    CHECK(approx(moved_p.at(0, 0), 0.25));
}

void unwritable() {
    // No tables, no banks or no target: noted (the order holds), never written.
    LiveFrame a, b;
    Target vt;
    add_draw(a, key(1), nullptr, nullptr, registers, {}, {}, vt.bytes.data(), nullptr);
    add_draw(b, key(1), nullptr, nullptr, registers, {}, {}, nullptr, nullptr);
    draw(a, 2, translate(0, 0, -10), 1, 0);  // no target
    draw(b, 2, translate(2, 0, -10), 1, 1);
    const auto pairs = summarize(&a, b);
    CHECK(pairs.size() == 2 && pairs[0] == 0 && pairs[1] == 1);
    CHECK(patch(a, b, pairs, context(a, b), 0.5) == 0);
    for (uint32_t r = 0; r < 9; ++r) CHECK(vt.untouched(r));
}

// Forty models under one camera that turns by `degrees` between the frames.
LiveFrame scene(double degrees, bool racing = true) {
    LiveFrame frame;
    frame.racing = racing;
    const M4 camera = rot_y(degrees * 3.14159265358979 / 180);
    for (uint32_t i = 0; i < 40; ++i) draw(frame, 100 + i, multiply(camera, translate(i, 0, -10 - double(i))), 1, 1);
    return frame;
}

void policy() {
    auto a = scene(0), b = scene(2), cut = scene(45), menu = scene(4, false);
    summarize(nullptr, a);
    CHECK(live_reason(nullptr, a) == Reason::no_previous);
    summarize(&a, b);
    CHECK(b.summary.camera.valid && b.summary.camera.votes == 40);
    CHECK(approx(b.summary.camera.angle_degrees(), 2, 1e-3));
    CHECK(live_reason(&a, b) == Reason::blend);
    // A camera cut shows the two frames as they are.
    summarize(&b, cut);
    CHECK(live_reason(&b, cut) == Reason::camera_cut);
    // So does a frame outside the race proper, on either side.
    summarize(&b, menu);
    CHECK(live_reason(&b, menu) == Reason::not_racing);
    CHECK(live_reason(nullptr, menu) == Reason::not_racing);
    // Fewer than 95% of the draws paired.
    auto few = scene(4);
    few.keys.resize(30); few.matrices.resize(30); few.draws.resize(30);
    summarize(&b, few);
    CHECK(live_reason(&b, few) == Reason::pairing);
}

void spacing() {
    CHECK(approx(blend_t(0, 1), 0.5));
    CHECK(approx(blend_t(0, 3), 0.25) && approx(blend_t(2, 3), 0.75));
}
}

int main() {
    patching();
    unwritable();
    policy();
    spacing();
    if (failures) {
        std::fprintf(stderr, "frame blend live checks failed: %d\n", failures);
        return 1;
    }
    std::puts("Frame blend live checks passed");
}
