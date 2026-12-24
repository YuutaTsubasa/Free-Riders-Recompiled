// Photo mode (photo_mode.h): knuckleslee's camera, controls and constant
// patch (PR #467, GPL-3.0: windows-core/src/live/photo_mode.h, photo_probe.h).
#include "photo_mode.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace sfr::photo {
using namespace interp;

bool enabled() {
    static const bool on = [] {
        const char* text = std::getenv("SFR_PHOTO_MODE");
        return text && *text == '1';
    }();
    return on;
}

double stick(int16_t value) {
    const double magnitude = std::min(32767, std::abs(int(value)));
    return magnitude <= 8000 ? 0 : std::copysign((magnitude - 8000) / 24767, double(value));
}

M4 orientation(double yaw, double pitch, double roll) {
    constexpr double degree = 3.14159265358979 / 180;
    return multiply(rotation_matrix({yaw * degree, 0, 1, 0}, 1),
                    multiply(rotation_matrix({pitch * degree, 1, 0, 0}, 1), rotation_matrix({roll * degree, 0, 0, 1}, 1)));
}

void Camera::rotate(double yaw, double pitch) {
    v[3] = std::remainder(v[3] + yaw, 360);
    v[4] = std::clamp(v[4] + pitch, -89.0, 89.0);
}

void Camera::move(const Controls& c, double seconds) {
    const double turn = (speed == 0 ? 20 : 60) * seconds;
    if (c.rx || c.ry) rotate(-c.rx * turn, c.ry * turn);
    v[5] = std::remainder(v[5] + c.roll * turn, 360);
    const double distance = speeds[std::min(speed, 2u)] * seconds, x = c.lx, z = -c.ly;
    const M4 axes = orientation(v[3], v[4], v[5]);
    for (unsigned i = 0; i < 3; ++i) v[i] += (axes[i][0] * x + axes[i][2] * z) * distance;
    v[1] += (c.up - c.down) * distance;
}

Offset offset(const std::array<double, 6>& v) {
    M4 camera = orientation(v[3], v[4], v[5]);
    for (unsigned i = 0; i < 3; ++i) camera[i][3] = v[i];
    Offset out;
    out.zero = std::all_of(v.begin(), v.end(), [](double x) { return x == 0; });
    out.forward = camera;
    invert(camera, out.back);
    out.rotation = out.back;
    for (unsigned i = 0; i < 3; ++i) out.rotation[i][3] = 0;
    return out;
}

Slots slots(const std::vector<Constant>& constants, uint64_t hash) {
    Slots s;
    for (const auto& c : constants) {
        const Slot slot{c.first, c.count};
        if (c.name == "u_ProjectionMatrix") s.projection = slot;
        if (c.rule == Rule::model_view) s.mv = slot;
        else if (c.rule == Rule::projection) s.mvp = slot;
        else if (c.rule == Rule::normal) s.normal = slot;
        else if (c.rule == Rule::bones) s.bones = slot;
        else if (c.rule == Rule::bone_normals) s.bone_normals = slot;
        else if (c.rule == Rule::direction) {
            // LightSource[0..2] are colours, even when their RGB has unit length.
            if (c.name == "u_LightSource" && c.count == 4) s.dirs[1] = {uint16_t(c.first + 3), 1};
            else if (c.name == "g_olsSunDir" && c.count == 1) s.dirs[0] = slot;
            else if (c.name == "g_hlGroundUp" && c.count == 1) s.dirs[2] = slot;
        }
        // His shadow projectors: rows of a texture matrix that take a view
        // position to the shadow map's, verified shader by shader (the other
        // rows, and other shaders' texture matrices, carry UVs).
        if (c.rule == Rule::texture_matrix && c.count >= 8 &&
            (((hash == 0xF50534A3751C9E13ull || hash == 0x5D44EE84E7E14113ull) && c.first == 8) ||
             (hash == 0xE8ECEFD5EF7BD3ADull && c.first == 214)))
            s.shadow_projector = {uint16_t(c.first + 4), 4};
        // The rider: skinned view position, TextureMatrix[12..15], its shadow.
        if (c.name == "u_TextureMatrix" && hash == 0x44CF78CC2CA135EBull && c.first == 116 && c.count == 16)
            s.shadow_projector = {uint16_t(c.first + 12), 4};
    }
    return s;
}

void keep_used(Slots& s, std::span<const Slot> used) {
    const auto active = [&](Slot& slot) {
        if (!slot.count) return;
        if (std::none_of(used.begin(), used.end(), [&](const Slot& r) {
                return slot.first < r.first + r.count && r.first < slot.first + slot.count;
            }))
            slot.count = 0;
    };
    active(s.mv), active(s.mvp), active(s.projection), active(s.normal), active(s.bones), active(s.bone_normals);
    active(s.shadow_projector);
    for (auto& d : s.dirs) active(d);
}

namespace {
bool finite(const M4& m) {
    for (const auto& row : m)
        for (double x : row)
            if (!std::isfinite(x)) return false;
    return true;
}
bool same(const M4& a, const M4& b) {
    for (unsigned i = 0; i < 4; ++i)
        for (unsigned j = 0; j < 4; ++j)
            if (std::abs(a[i][j] - b[i][j]) > 1e-4 * std::max(1.0, std::abs(b[i][j]))) return false;
    return true;
}
}

bool Scene::set(const M4& p) {
    if (!finite(p) || std::abs(p[1][1]) < 1e-8 || std::abs(p[3][0]) > 1e-4 || std::abs(p[3][1]) > 1e-4 ||
        std::abs(p[3][2]) < 1e-4 || std::abs(p[3][3]) > 1e-4 || !invert(p, inverse))
        return false;
    projection = p;
    valid = true;
    return true;
}

unsigned patch_dirs(const Slots& s, const Offset& o, float* bank) {
    if (o.zero) return 0;
    unsigned patched = 0;
    for (const auto& d : s.dirs) {
        if (!d.count) continue;
        float* r = bank + 4 * d.first;
        const double v[3] = {r[0], r[1], r[2]};
        if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) continue;
        for (unsigned i = 0; i < 3; ++i)
            r[i] = float(o.rotation[i][0] * v[0] + o.rotation[i][1] * v[1] + o.rotation[i][2] * v[2]);
        ++patched;
    }
    return patched;
}

Result patch(const Slots& s, const Offset& o, float* bank, Scene& scene) {
    M4 view = identity(), clip = identity();
    Scene projection;
    if (s.bones.count) {
        if (s.bones.count % 4 || s.bone_normals.count % 3) return Result::unknown;
        if (s.projection.count == 4 && projection.set(load(bank, s.projection.first, 4))) scene = projection;
        bool any = false;
        for (uint32_t k = 0; k < s.bones.count; k += 4) {
            // Unused entries of a declared palette may be zero or stale.
            const M4 bone = load(bank, s.bones.first + k, 4);
            if (finite(bone) && affine(bone)) any = true;
        }
        if (!any) return Result::unknown;
    } else {
        if (s.mvp.count != 4) return Result::unknown;
        clip = load(bank, s.mvp.first, 4);
        if (!finite(clip)) return Result::unknown;
        if (s.mv.count >= 3 && s.mv.count <= 4) {
            view = load(bank, s.mv.first, s.mv.count);
            M4 inverse;
            if (!finite(view) || !affine(view)) return Result::unknown;
            if (invert(view, inverse)) {
                const M4 p = multiply(clip, inverse);
                if (affine(p)) return Result::screen_space;
                if (!projection.set(p)) return Result::unknown;
                scene = projection;
            } else {
                // Flattened geometry (a blob shadow) can have a singular MV:
                // check it against the scene's projection.
                if (!scene.valid || !same(clip, multiply(scene.projection, view))) return Result::unknown;
                projection = scene;
            }
        } else {
            if (affine(clip)) return Result::screen_space;
            if (!scene.valid) return Result::unknown;
            projection = scene;
            view = multiply(scene.inverse, clip);
            if (!finite(view)) return Result::unknown;
            if (!affine(view)) return Result::own_camera;
        }
    }
    if (s.shadow_projector.count && !finite(load(bank, s.shadow_projector.first, 4))) return Result::unknown;
    if (o.zero) return Result::moved;
    if (s.bones.count) {
        for (uint32_t k = 0; k < s.bones.count; k += 4) {
            const M4 bone = load(bank, s.bones.first + k, 4);
            if (finite(bone) && affine(bone)) store(bank, s.bones.first + k, 4, multiply(o.back, bone));
        }
        for (uint32_t k = 0; k < s.bone_normals.count; k += 3)
            store(bank, s.bone_normals.first + k, 3, multiply(o.rotation, load(bank, s.bone_normals.first + k, 3, 3)), 3);
    } else {
        if (s.mv.count >= 3 && s.mv.count <= 4) store(bank, s.mv.first, s.mv.count, multiply(o.back, view));
        // Also the view-space vertices the CPU builds (their MVP is just P).
        store(bank, s.mvp.first, 4, multiply(projection.projection, multiply(o.back, multiply(projection.inverse, clip))));
    }
    // T' * (C^-1 * MV) = T * MV: the shadow map's coordinates stay put
    // while the picture moves.
    if (s.shadow_projector.count)
        store(bank, s.shadow_projector.first, 4, multiply(load(bank, s.shadow_projector.first, 4), o.forward));
    if (s.normal.count >= 3) store(bank, s.normal.first, 3, multiply(o.rotation, load(bank, s.normal.first, 3, 3)), 3);
    patch_dirs(s, o, bank);
    return Result::moved;
}

uint64_t xxh64(std::span<const uint8_t> bytes, uint64_t seed) {
    constexpr uint64_t p1 = 11400714785074694791ull, p2 = 14029467366897019727ull, p3 = 1609587929392839161ull,
                       p4 = 9650029242287828579ull, p5 = 2870177450012600261ull;
    const auto rotl = [](uint64_t x, int r) { return (x << r) | (x >> (64 - r)); };
    const auto read64 = [&](size_t at) {
        uint64_t v = 0;
        for (int i = 7; i >= 0; --i) v = (v << 8) | bytes[at + size_t(i)];
        return v;
    };
    const auto read32 = [&](size_t at) {
        uint32_t v = 0;
        for (int i = 3; i >= 0; --i) v = (v << 8) | bytes[at + size_t(i)];
        return v;
    };
    const auto round = [&](uint64_t acc, uint64_t input) { return rotl(acc + input * p2, 31) * p1; };
    const auto merge = [&](uint64_t acc, uint64_t value) { return (acc ^ round(0, value)) * p1 + p4; };
    const size_t size = bytes.size();
    size_t at = 0;
    uint64_t h;
    if (size >= 32) {
        uint64_t v1 = seed + p1 + p2, v2 = seed + p2, v3 = seed, v4 = seed - p1;
        for (; at + 32 <= size; at += 32) {
            v1 = round(v1, read64(at)), v2 = round(v2, read64(at + 8));
            v3 = round(v3, read64(at + 16)), v4 = round(v4, read64(at + 24));
        }
        h = rotl(v1, 1) + rotl(v2, 7) + rotl(v3, 12) + rotl(v4, 18);
        h = merge(h, v1), h = merge(h, v2), h = merge(h, v3), h = merge(h, v4);
    } else {
        h = seed + p5;
    }
    h += uint64_t(size);
    for (; at + 8 <= size; at += 8) h = rotl(h ^ round(0, read64(at)), 27) * p1 + p4;
    if (at + 4 <= size) {
        h = rotl(h ^ (uint64_t(read32(at)) * p1), 23) * p2 + p3;
        at += 4;
    }
    for (; at < size; ++at) h = rotl(h ^ (uint64_t(bytes[at]) * p5), 11) * p1;
    h ^= h >> 33;
    h *= p2;
    h ^= h >> 29;
    h *= p3;
    h ^= h >> 32;
    return h;
}

Step Mode::step(const Input& input, bool paused, double seconds) {
    Step s;
    const auto pressed = [](bool now, bool before) { return now && !before; };
    seconds = std::clamp(seconds, 0.0, 0.1);  // a hitch moves no further than a tenth of a second
    if (!active_) {
        if (releasing_ && !input.anything) releasing_ = false;
        if (pressed(input.enter, last_.enter)) {
            if (paused) {
                active_ = true;
                releasing_ = false;
                camera_.reset();
                s.entered = true;
            } else {
                s.refused = true;
            }
        }
    } else if (!paused || pressed(input.exit, last_.exit) || pressed(input.enter, last_.enter)) {
        active_ = false;
        releasing_ = input.anything;
        camera_.reset();
        s.exited = true;
    } else {
        if (pressed(input.reset, last_.reset)) camera_.reset(), s.reset = true;
        if (pressed(input.speed, last_.speed)) camera_.speed = (camera_.speed + 1) % 3, s.speed = true;
        s.shot = pressed(input.shot, last_.shot);
        s.hints = pressed(input.hints, last_.hints);
        camera_.move(input.controls, seconds);
    }
    last_ = input;
    return s;
}
}
