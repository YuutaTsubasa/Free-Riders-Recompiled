// knuckleslee's interpolation unit tests (windows-core/tests/live_interp_test.cpp,
// PR #467): the same cases and numbers, on the ported code.
#include "frame_blend.h"
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

using namespace sfr::interp;

namespace {
int failures = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)
bool approx(double a, double b, double eps = 1e-4) { return std::abs(a - b) <= eps; }
const double deg = 3.14159265358979 / 180;

M4 rot_y(double a) {
    Rotation r;
    r.angle = std::abs(a); r.ax = 0; r.ay = a < 0 ? -1 : 1; r.az = 0;
    return rotation_matrix(r, 1);
}
M4 translate(double x, double y, double z) {
    M4 m = identity();
    m[0][3] = x; m[1][3] = y; m[2][3] = z;
    return m;
}
double angle_between(const M4& a, const M4& b) {
    M4 ai;
    invert(a, ai);
    Rotation r;
    rotation(multiply(b, ai), r);
    return r.angle;
}
bool same(const M4& a, const M4& b, double eps = 1e-4) {
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            if (!approx(a[i][j], b[i][j], eps)) return false;
    return true;
}
Constants table(std::initializer_list<std::pair<const char*, std::pair<uint16_t, uint16_t>>> list) {
    Constants t;
    for (const auto& [name, range] : list) t.push_back({name, range.first, range.second, rule_for(name)});
    return t;
}
M4 perspective() {
    M4 P = identity();
    P[0][0] = 1.2; P[1][1] = 0.7; P[2][2] = 1.001; P[2][3] = -0.1; P[3][2] = 1; P[3][3] = 0;
    return P;
}

void affine_steps() {
    const M4 a = multiply(translate(1, 2, -10), rot_y(5 * deg)), b = multiply(translate(0, 0, 1), multiply(rot_y(10 * deg), a));
    M4 out;
    CHECK(interpolate_affine(a, b, 0.5, out) == Result::rigid);
    CHECK(approx(angle_between(a, out), 5 * deg, 1e-6));
    CHECK(interpolate_affine(a, a, 0.5, out) == Result::same && out == a);
    const M4 wide = multiply(rot_y(90 * deg), a);
    CHECK(interpolate_affine(a, wide, 0.5, out) == Result::reject && out == a);
    M4 scaled = a;
    scaled[0][0] *= 1.5;
    CHECK(interpolate_affine(a, scaled, 0.5, out) == Result::lerp);
}

void blend_rules() {
    // mv c0..3, MVP c4..7, texture matrix c8, light dir c9, unknown c10
    const auto t = table({{"u_ModelViewMatrix", {0, 4}}, {"u_ModelViewProjectionMatrix", {4, 4}}, {"u_TextureMatrix", {8, 1}},
                          {"g_olsSunDir", {9, 1}}, {"u_Fog", {10, 1}}});
    std::vector<float> av(1024, 0), bv(1024, 0), ov(1024, 0), ap(1024, 0), bp(1024, 0), op(1024, 0);
    const M4 P = perspective();
    const M4 mva = translate(0, -1, -20), mvb = multiply(rot_y(2 * deg), multiply(translate(0, 0, 0.8), mva));
    store(av.data(), 0, 4, mva); store(bv.data(), 0, 4, mvb);
    store(av.data(), 4, 4, multiply(P, mva)); store(bv.data(), 4, 4, multiply(P, mvb));
    av[32] = 0.9f; bv[32] = 0.1f; av[33] = 0.25f; bv[33] = 0.5f;  // UV scroll wrapping 0.9 -> 1.1 (stored 0.1); a plain step
    av[36] = 1; bv[36] = 0; bv[38] = 1;                             // sun direction x -> z
    av[40] = 5; bv[40] = 6;                                         // an unknown constant: N kept
    ov = av;
    FrameContext context;
    Counters counters;
    blend_draw(&t, nullptr, av.data(), ap.data(), bv.data(), bp.data(), context, 0.5, 0, ov.data(), op.data(), &counters);
    M4 expected;
    interpolate_affine(mva, mvb, 0.5, expected);
    CHECK(same(load(ov.data(), 0, 4), expected));
    CHECK(same(load(ov.data(), 4, 4), multiply(P, expected), 1e-3));
    CHECK(approx(ov[32], 1.0, 1e-6) && counters.counts["texmat_wrap"] == 1);
    CHECK(approx(ov[33], 0.375, 1e-6));
    CHECK(approx(ov[36], std::sqrt(0.5), 1e-5) && approx(ov[38], std::sqrt(0.5), 1e-5));
    CHECK(ov[40] == 5);
    // t=0 gives N's matrices; the naive mask lerps everything declared.
    ov = av;
    blend_draw(&t, nullptr, av.data(), ap.data(), bv.data(), bp.data(), context, 0.0, 0, ov.data(), op.data(), nullptr);
    CHECK(same(load(ov.data(), 0, 4), mva, 1e-5));
    ov = av;
    blend_draw(&t, nullptr, av.data(), ap.data(), bv.data(), bp.data(), context, 0.5, naive, ov.data(), op.data(), nullptr);
    CHECK(approx(ov[40], 5.5, 1e-6));
}

void bones() {
    // Five bones: three follow the body (+0.1 x), a limb turns 20 degrees about its own origin 3 units in front of the
    // camera (a large view-space step through the lever arm, a small step of its own), and a palette slot jumps 5 units.
    const auto t = table({{"u_ModelViewBoneMatrix", {0, 20}}});
    std::vector<float> av(1024, 0), bv(1024, 0), ov(1024, 0), p(1024, 0);
    const M4 body = translate(0.1, 0, 0);
    for (int k = 0; k < 3; ++k) {
        const M4 a = translate(k * 0.2, 0, -3);
        store(av.data(), 4 * k, 4, a);
        store(bv.data(), 4 * k, 4, multiply(body, a));
    }
    const M4 limb_a = translate(0, 0.5, -3), limb_b = multiply(translate(0.1, 0.5, -3), rot_y(20 * deg));
    store(av.data(), 12, 4, limb_a); store(bv.data(), 12, 4, limb_b);
    const M4 jump_a = translate(0, 1, -3), jump_b = translate(5, 1, -3);
    store(av.data(), 16, 4, jump_a); store(bv.data(), 16, 4, jump_b);
    FrameContext context;
    Counters counters;
    ov = av;
    blend_draw(&t, nullptr, av.data(), p.data(), bv.data(), p.data(), context, 0.5, 0, ov.data(), p.data(), &counters);
    CHECK(approx(angle_between(limb_a, load(ov.data(), 12, 4)), 10 * deg, 1e-5));    // the limb keeps its own motion
    CHECK(same(load(ov.data(), 16, 4), multiply(translate(0.05, 0, 0), jump_a), 1e-5));  // the reordered slot follows the body
    CHECK(counters.counts["bone_outlier_root"] == 1 && counters.counts["bone_rigid"] == 4);
    Counters v1;
    ov = av;
    blend_draw(&t, nullptr, av.data(), p.data(), bv.data(), p.data(), context, 0.5, bones_v1, ov.data(), p.data(), &v1);
    CHECK(approx(angle_between(limb_a, load(ov.data(), 12, 4)), 0, 1e-6));  // his first rule flattened the limb
    CHECK(v1.counts["bone_outlier_root"] == 2);
}

void take_next() {
    const auto t = table({{"u_ModelViewMatrix", {0, 4}}, {"gWvpMtx", {4, 4}}});
    std::vector<float> ov(1024, 0);
    FrameContext context;
    context.camera = decompose(multiply(translate(0, 0, 1), rot_y(4 * deg)));
    context.camera_votes = 100;
    const M4 P = perspective();
    context.pa = P; context.pb = P; context.pa_valid = context.pb_valid = true;
    const M4 mvb = translate(3, 0, -12);
    store(ov.data(), 0, 4, mvb); store(ov.data(), 4, 4, multiply(P, mvb));
    take_next_draw(&t, context, 0.5, ov.data(), nullptr);
    M4 ci;
    invert(power(context.camera, 1), ci);
    const M4 back = multiply(power(context.camera, 0.5), ci);
    CHECK(same(load(ov.data(), 0, 4), multiply(back, mvb), 1e-5));
    CHECK(same(load(ov.data(), 4, 4), multiply(P, multiply(back, mvb)), 1e-3));
    // An orthographic HUD matrix: unchanged.
    std::vector<float> hud(1024, 0);
    M4 ortho = identity();
    ortho[0][0] = 2.0 / 1280; ortho[1][1] = -2.0 / 720; ortho[0][3] = -1; ortho[1][3] = 1;
    const auto th = table({{"gWvpMtx", {0, 4}}});
    store(hud.data(), 0, 4, ortho);
    const auto copy = hud;
    take_next_draw(&th, context, 0.5, hud.data(), nullptr);
    CHECK(hud == copy);
}

Summary step(double yaw_deg, double tz, double pair = 1.0, double p11 = 0.7, double previous_p11 = 0.7) {
    Summary s;
    s.has_previous = true;
    s.pair_rate = pair;
    s.camera.valid = true;
    s.camera.votes = 300;
    s.camera.step = decompose(multiply(translate(0, 0, tz), rot_y(yaw_deg * deg)));
    s.projection_valid = s.previous_projection_valid = true;
    s.p11 = p11;
    s.previous_p11 = previous_p11;
    return s;
}

void policy() {
    CHECK(decide(step(0.6, 1.6), step(0.62, 1.7)) == Reason::blend);              // a corner: 0.55-0.62 degrees a frame
    CHECK(decide(step(2.6, 1.0), step(6.0, 1.0)) == Reason::camera_acceleration);  // a pitch swing
    CHECK(decide(step(1.9, 1.6), step(1.9, 1.6)) == Reason::blend);                // steady
    CHECK(decide(step(0, 1.6), step(0, 1.6, 0.82)) == Reason::pairing);            // a cut or an event starting
    CHECK(decide(step(0, 1.6), step(40, 1.6)) == Reason::camera_cut);
    CHECK(decide(step(0, 1.0), step(0, 5.0)) == Reason::camera_acceleration);      // a translation jump
    CHECK(decide(step(0, 1, 1, 1.257, 1.140), step(0, 1, 1, 1.389, 1.257)) == Reason::blend);  // zoom steady at +10%
    CHECK(decide(step(0, 1, 1, 1.921, 1.715), step(0, 1, 1, 1.921, 1.921)) == Reason::zoom_acceleration);  // +12% -> 0%
    Summary none;
    CHECK(decide(step(0, 1), none) == Reason::no_previous);
    auto resized = step(0, 1);
    resized.resized = true;
    CHECK(decide(step(0, 1), resized) == Reason::resized);
    auto few = step(10, 1);
    few.camera.votes = 5;
    CHECK(decide(step(0, 1), few) == Reason::blend);  // camera not trusted: no camera checks
    CHECK(std::string(reason_name(Reason::zoom_acceleration)) == "fov_accel");
    // Blend only between two race frames; menus override for diagnosis; then the policy.
    const auto ok = step(0.6, 1.6), okb = step(0.62, 1.7), bad = step(2.6, 1.0), badb = step(6.0, 1.0);
    CHECK(decide_live(ok, okb, true, true, false, true) == Reason::blend);
    CHECK(decide_live(ok, okb, false, true, false, true) == Reason::not_racing);   // the race just started
    CHECK(decide_live(ok, okb, true, false, false, true) == Reason::not_racing);   // the race just ended
    CHECK(decide_live(ok, okb, false, false, false, true) == Reason::not_racing);
    CHECK(decide_live(ok, okb, false, false, true, true) == Reason::blend);        // menus override
    CHECK(decide_live(bad, badb, true, true, false, true) == Reason::camera_acceleration);
    CHECK(decide_live(bad, badb, true, true, false, false) == Reason::blend);      // fallback off
    CHECK(decide_live(bad, badb, false, true, false, false) == Reason::not_racing);  // ...but never outside races
    CHECK(decide_live(ok, none, true, true, false, false) == Reason::no_previous);
    CHECK(decide_live(ok, okb, true, true, false, true, true) == Reason::not_racing);  // paused
    CHECK(std::string(reason_name(Reason::not_racing)) == "not_racing");
}

void most_common_cluster() {
    const M4 a = translate(0, 0, 1), b = translate(0, 0, 2);
    const auto [m, n] = most_common({a, b, a, translate(0, 0, 1.00001)}, 1e-3);
    CHECK(n == 3 && same(m, a));
    CHECK(most_common({}, 1e-3).second == 0);
}
}

int main() {
    affine_steps();
    blend_rules();
    bones();
    take_next();
    policy();
    most_common_cluster();
    if (failures) {
        std::fprintf(stderr, "frame blend checks failed: %d\n", failures);
        return 1;
    }
    std::puts("Frame blend checks passed");
}
