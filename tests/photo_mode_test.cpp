// Photo mode (photo_mode.h). The camera cases and numbers are knuckleslee's
// (windows-core/tests/live_photo_test.cpp, PR #467: gates, movement and
// controls), on the ported code.
#include "photo_mode.h"
#include <cmath>
#include <cstdio>
#include <map>
#include <string>

using namespace sfr;
using namespace sfr::interp;
namespace photo = sfr::photo;

namespace {
int failures = 0;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)
bool approx(double a, double b, double eps = 1e-6) { return std::abs(a - b) <= eps; }

// His pad as our controls.
photo::Controls pad(int16_t lx = 0, int16_t ly = 0, int16_t rx = 0, int16_t ry = 0, uint8_t lt = 0, uint8_t rt = 0,
                    int roll = 0) {
    return {photo::stick(lx), photo::stick(ly), photo::stick(rx), photo::stick(ry), lt / 255.0, rt / 255.0, roll};
}

void gates() {
    // His words: race 0x1000, controller 0x2000 in state 11, pause owner 0x3000 held.
    std::map<uint64_t, uint32_t> words{{0x83E52F8C, 0x1000}, {0x1050, 0x2000}, {0x2008, 11}, {0x2828, 0x3000}, {0x307B, 1}};
    const auto read = [&](uint64_t a, unsigned) -> std::optional<uint32_t> {
        const auto it = words.find(a);
        return it == words.end() ? std::nullopt : std::optional(it->second);
    };
    CHECK(photo::race_paused(read));
    words[0x307B] = 0;
    CHECK(!photo::race_paused(read));  // the pause owner is not held
    CHECK(race_running(read));
    words[0x307B] = 1;
    words[0x2008] = 1;
    CHECK(!photo::race_paused(read));  // not the race proper
    words[0x2008] = 10;
    CHECK(photo::race_paused(read));
    words.erase(0x2828);
    CHECK(!photo::race_paused(read));
}

void movement() {
    photo::Camera c;
    c.move(pad(0, 32767), 1);
    CHECK(approx(c.v[2], -10));
    c.move(pad(0, -32768), 1);
    CHECK(approx(c.v[2], 0));
    c.move(pad(32767), 1);
    CHECK(approx(c.v[0], 10));
    c.move(pad(-32767), 1);
    CHECK(approx(c.v[0], 0));
    c.move(pad(0, 0, 0, 0, 0, 255), 1);
    CHECK(approx(c.v[1], 10));
    c.move(pad(0, 0, 0, 0, 255, 0), 1);
    CHECK(approx(c.v[1], 0));
    c.move(pad(0, 0, -32767), 1.5);
    CHECK(approx(c.v[3], 90));
    c.move(pad(0, 32767), 1);
    CHECK(approx(c.v[0], -10) && approx(c.v[2], 0));  // facing left, forward
    c = {};
    c.move(pad(0, 0, 0, 32767), 0.5);
    CHECK(approx(c.v[4], 30));
    c.move(pad(0, 32767), 1);
    CHECK(approx(c.v[1], 5) && approx(c.v[2], -10 * std::cos(3.14159265358979 / 6)));
    c.move(pad(0, 0, 0, 32767), 10);
    CHECK(c.v[4] == 89);
    c.move(pad(0, 0, 0, -32767), 10);
    CHECK(c.v[4] == -89);
    c = {};
    c.move(pad(0, 0, 32767, -32767), 0.5);
    CHECK(approx(c.v[3], -30) && approx(c.v[4], -30));
    c = {};
    c.move(pad(0, 0, 0, 0, 0, 0, 1), 1.5);
    CHECK(approx(c.v[5], 90));
    const auto rolled = photo::offset(c.v);
    CHECK(approx(rolled.back[1][0], -1));  // the right edge goes down on screen
    c.move(pad(32767), 1);
    CHECK(approx(c.v[0], 0) && approx(c.v[1], 10));  // the rolled camera's own right
    c.move(pad(0, 0, 0, 0, 0, 255), 1);
    CHECK(approx(c.v[1], 20));  // lifting keeps the game camera's up
    c = {};
    c.move(pad(8000, -8000, 7999, -7999), 5);
    CHECK(c.v == photo::Camera{}.v);  // inside the dead zone
    photo::Camera a, b;
    a.move(pad(32767), 1);
    for (unsigned i = 0; i < 4; ++i) b.move(pad(32767), 0.25);
    CHECK(a.v == b.v);
    c = {};
    c.speed = 0;
    c.move(pad(0, 32767, 32767), 1);
    CHECK(approx(c.v[3], -20) && approx(std::hypot(c.v[0], c.v[2]), 2));
}

void controls() {
    photo::Mode m;
    photo::Input none, in;
    // Not paused: the key is refused.
    in.enter = true;
    CHECK(m.step(in, false, 0.016).refused && !m.active());
    // Held over: a fresh press is needed.
    CHECK(!m.step(in, true, 0.016).entered && !m.active());
    m.step(none, true, 0.016);
    CHECK(m.step(in, true, 0.016).entered && m.active() && m.holding());
    photo::Input moving;
    moving.controls = pad(0, 32767);
    m.step(moving, true, 0.05);
    CHECK(approx(m.camera().v[2], -0.5));
    // Hitches move a tenth of a second at most.
    m.step(moving, true, 5);
    CHECK(approx(m.camera().v[2], -1.5));
    photo::Input reset;
    reset.reset = true;
    CHECK(m.step(reset, true, 0.016).reset && m.camera().v == photo::Camera{}.v);
    photo::Input speed;
    speed.speed = true;
    for (unsigned want : {2u, 0u, 1u}) {
        m.step(none, true, 0.016);
        m.step(speed, true, 0.016);
        CHECK(m.camera().speed == want);
        m.step(speed, true, 0.016);
        CHECK(m.camera().speed == want);
    }
    photo::Input shot;
    shot.shot = true;
    CHECK(m.step(shot, true, 0.016).shot);
    CHECK(!m.step(shot, true, 0.016).shot);
    // B leaves; the game's input stays held until B is let go.
    photo::Input b;
    b.exit = b.anything = true;
    b.controls = pad(32767);
    const auto out = m.step(b, true, 0.016);
    CHECK(out.exited && !m.active() && m.holding() && m.camera().v == photo::Camera{}.v);
    CHECK(!m.step(b, true, 0.016).exited && m.holding());
    m.step(none, true, 0.016);
    CHECK(!m.holding());
    // The race leaving its pause leaves photo mode.
    m.step(in, true, 0.016);
    CHECK(m.active());
    CHECK(m.step(none, false, 0.016).exited && !m.active() && !m.holding());
    // The key leaves too, and the next press enters again.
    m.step(none, true, 0.016);
    m.step(in, true, 0.016);
    m.step(none, true, 0.016);
    in.anything = true;
    CHECK(m.step(in, true, 0.016).exited && m.holding());
    m.step(none, true, 0.016);
    CHECK(m.step(in, true, 0.016).entered);
}

M4 translate(double x, double y, double z) {
    M4 m = identity();
    m[0][3] = x, m[1][3] = y, m[2][3] = z;
    return m;
}
M4 perspective() {
    M4 p{};
    p[0][0] = 1.2, p[1][1] = 2.1, p[2][2] = -1.001, p[2][3] = -0.2, p[3][2] = -1;
    return p;
}
std::array<double, 4> apply(const M4& m, std::array<double, 4> v) {
    std::array<double, 4> out{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out[i] += m[i][j] * v[j];
    return out;
}

void patching() {
    const std::vector<Constant> table{{"u_ModelViewMatrix", 0, 4, Rule::model_view},
                                      {"u_ModelViewProjectionMatrix", 4, 4, Rule::projection},
                                      {"u_NormalMatrix", 8, 3, Rule::normal},
                                      {"g_olsSunDir", 11, 1, Rule::direction},
                                      {"u_TexBaseAlpha", 12, 1, Rule::scalar}};
    const auto s = photo::slots(table, 0);
    CHECK(s.mv.count == 4 && s.mvp.first == 4 && s.normal.count == 3 && s.dirs[0].first == 11 && !s.bones.count);
    const M4 mv = translate(1, 2, -5), p = perspective();
    std::array<float, 1024> bank{};
    store(bank.data(), 0, 4, mv);
    store(bank.data(), 4, 4, multiply(p, mv));
    store(bank.data(), 8, 3, identity(), 3);
    bank[44] = 0, bank[45] = 0, bank[46] = 1;
    // The free camera 3 units to the right: the point drawn at the old
    // camera's +x 3 now sits straight ahead.
    photo::Camera c;
    c.v[0] = 3;
    photo::Scene scene;
    CHECK(photo::patch(s, photo::offset(c.v), bank.data(), scene) == photo::Result::moved && scene.valid);
    const M4 moved = load(bank.data(), 0, 4);
    const auto point = apply(moved, {2, -2, 0, 1});  // model (2,-2,0) is view (3,0,-5)
    CHECK(approx(point[0], 0, 1e-5) && approx(point[1], 0, 1e-5) && approx(point[2], -5, 1e-5));
    const auto clip = apply(load(bank.data(), 4, 4), {2, -2, 0, 1});
    const auto expected = apply(p, {0, 0, -5, 1});
    for (int i = 0; i < 4; ++i) CHECK(approx(clip[i], expected[i], 1e-4));
    // A yawed camera turns the normals and the sun with it.
    std::array<float, 1024> turned{};
    store(turned.data(), 0, 4, mv);
    store(turned.data(), 4, 4, multiply(p, mv));
    store(turned.data(), 8, 3, identity(), 3);
    turned[44] = 0, turned[45] = 0, turned[46] = 1;
    c = {};
    c.v[3] = 90;
    photo::Scene other;
    CHECK(photo::patch(s, photo::offset(c.v), turned.data(), other) == photo::Result::moved);
    CHECK(approx(turned[44], -1, 1e-5) && approx(turned[46], 0, 1e-5));
    CHECK(approx(turned[8 * 4 + 2], -1, 1e-5));  // normal matrix row 0 picks z
    // 2D: an orthographic MVP is left as it is.
    std::array<float, 1024> flat{};
    M4 ortho = identity();
    ortho[0][0] = 2.0 / 1280, ortho[1][1] = -2.0 / 720, ortho[0][3] = -1, ortho[1][3] = 1;
    store(flat.data(), 0, 4, identity());
    store(flat.data(), 4, 4, ortho);
    const auto before = flat;
    CHECK(photo::patch(s, photo::offset(c.v), flat.data(), scene) == photo::Result::screen_space && flat == before);
    // An MVP alone: moved through the scene's projection.
    const std::vector<Constant> mvp_only{{"gWvpMtx", 0, 4, Rule::projection}};
    const auto only = photo::slots(mvp_only, 0);
    std::array<float, 1024> up{};
    store(up.data(), 0, 4, p);  // view-space vertices: MVP is P
    c = {};
    c.v[2] = 2;  // two units back
    CHECK(photo::patch(only, photo::offset(c.v), up.data(), scene) == photo::Result::moved);
    const auto far = apply(load(up.data(), 0, 4), {0, 0, -5, 1});
    const auto want = apply(p, {0, 0, -7, 1});
    for (int i = 0; i < 4; ++i) CHECK(approx(far[i], want[i], 1e-4));
    photo::Scene empty;
    std::array<float, 1024> unknown{};
    store(unknown.data(), 0, 4, p);
    CHECK(photo::patch(only, photo::offset(c.v), unknown.data(), empty) == photo::Result::unknown);
    // A camera of its own (the pause ring's 45 degrees, not the scene's P).
    M4 ring{};
    ring[0][0] = 1.358, ring[1][1] = 2.41421, ring[2][2] = -1.0001, ring[2][3] = 139.165, ring[3][2] = -1, ring[3][3] = 140.151;
    std::array<float, 1024> menu{};
    store(menu.data(), 0, 4, ring);
    const auto untouched = menu;
    CHECK(photo::patch(only, photo::offset(c.v), menu.data(), scene) == photo::Result::own_camera && menu == untouched);
    // Bones: each live bone moves, the MVP (the projection) does not.
    const std::vector<Constant> skinned{{"u_ProjectionMatrix", 0, 4, Rule::keep},
                                        {"u_ModelViewBoneMatrix", 4, 8, Rule::bones}};
    const auto bones = photo::slots(skinned, 0);
    std::array<float, 1024> palette{};
    store(palette.data(), 0, 4, p);
    store(palette.data(), 4, 4, mv);  // bone 0; bone 1 is all zeros (unused)
    c = {};
    c.v[0] = 3;
    photo::Scene skin;
    CHECK(photo::patch(bones, photo::offset(c.v), palette.data(), skin) == photo::Result::moved && skin.valid);
    CHECK(approx(load(palette.data(), 4, 4)[0][3], -2, 1e-5) && palette[8 * 4] == 0);
    CHECK(approx(load(palette.data(), 0, 4)[0][0], 1.2, 1e-6));
    // A slot the shader never reads is dropped.
    auto used = photo::slots(table, 0);
    const photo::Slot reads[] = {{4, 4}};
    photo::keep_used(used, reads);
    CHECK(!used.mv.count && used.mvp.count == 4 && !used.normal.count && !used.dirs[0].count);
    // His verified shadow projectors, by hash.
    const std::vector<Constant> rider{{"u_TextureMatrix", 116, 16, Rule::texture_matrix}};
    CHECK(photo::slots(rider, 0x44CF78CC2CA135EBull).shadow_projector.first == 128);
    CHECK(!photo::slots(rider, 1).shadow_projector.count);
}

void hashing() {
    CHECK(photo::xxh64({}) == 0xEF46DB3751D8E999ull);
    const std::string abc = "abc";
    CHECK(photo::xxh64({reinterpret_cast<const uint8_t*>(abc.data()), abc.size()}) == 0x44BC2CF5AD770999ull);
}
}

int main() {
    gates();
    movement();
    controls();
    patching();
    hashing();
    if (failures) std::fprintf(stderr, "%d failures\n", failures);
    else std::puts("photo_mode tests passed");
    return failures ? 1 : 0;
}
