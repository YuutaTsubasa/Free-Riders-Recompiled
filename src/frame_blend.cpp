// Ported from knuckleslee's windows-core/src/live/interp.cpp (PR #467).
#include "frame_blend.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <unordered_map>

namespace sfr::interp {
// ---------------------------------------------------------------- matrices
M4 identity() {
    M4 m{};
    for (int i = 0; i < 4; ++i) m[i][i] = 1;
    return m;
}

M4 multiply(const M4& a, const M4& b) {
    M4 r{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            double s = 0;
            for (int k = 0; k < 4; ++k) s += a[i][k] * b[k][j];
            r[i][j] = s;
        }
    return r;
}

bool invert(const M4& m, M4& out) {
    double a[4][8];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 8; ++j) a[i][j] = j < 4 ? m[i][j] : (j - 4 == i ? 1 : 0);
    for (int c = 0; c < 4; ++c) {
        int p = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::abs(a[r][c]) > std::abs(a[p][c])) p = r;
        if (std::abs(a[p][c]) < 1e-12) return false;
        if (p != c)
            for (int j = 0; j < 8; ++j) std::swap(a[p][j], a[c][j]);
        const double pivot = a[c][c];
        for (int j = 0; j < 8; ++j) a[c][j] /= pivot;
        for (int r = 0; r < 4; ++r)
            if (r != c) {
                const double f = a[r][c];
                if (f != 0)
                    for (int j = 0; j < 8; ++j) a[r][j] -= f * a[c][j];
            }
    }
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) out[i][j] = a[i][j + 4];
    return true;
}

M4 lerp(const M4& a, const M4& b, double t) {
    M4 r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) r[i][j] = a[i][j] + t * (b[i][j] - a[i][j]);
    return r;
}

M4 load(const float* bank, uint32_t first, uint32_t rows, uint32_t cols) {
    M4 m = identity();
    for (uint32_t r = 0; r < rows; ++r)
        for (uint32_t c = 0; c < 4; ++c) m[r][c] = c < cols ? double(bank[4 * (first + r) + c]) : (r == c ? 1 : 0);
    return m;
}

void store(float* bank, uint32_t first, uint32_t rows, const M4& m, uint32_t cols) {
    for (uint32_t r = 0; r < rows; ++r)
        for (uint32_t c = 0; c < cols; ++c) bank[4 * (first + r) + c] = float(m[r][c]);
}

bool affine(const M4& m) {
    return std::abs(m[3][0]) < 1e-4 && std::abs(m[3][1]) < 1e-4 && std::abs(m[3][2]) < 1e-4 && std::abs(m[3][3] - 1) < 1e-4;
}

bool rotation(const M4& d, Rotation& out) {
    double error = 0;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            double s = 0;
            for (int k = 0; k < 3; ++k) s += d[k][i] * d[k][j];
            error = std::max(error, std::abs(s - (i == j)));
        }
    if (error > 0.02) return false;
    const double trace = d[0][0] + d[1][1] + d[2][2];
    double w, x, y, z;
    if (trace > 0) {
        const double s = std::sqrt(trace + 1) * 2;
        w = s / 4; x = (d[2][1] - d[1][2]) / s; y = (d[0][2] - d[2][0]) / s; z = (d[1][0] - d[0][1]) / s;
    } else if (d[0][0] > d[1][1] && d[0][0] > d[2][2]) {
        const double s = std::sqrt(1 + d[0][0] - d[1][1] - d[2][2]) * 2;
        w = (d[2][1] - d[1][2]) / s; x = s / 4; y = (d[0][1] + d[1][0]) / s; z = (d[0][2] + d[2][0]) / s;
    } else if (d[1][1] > d[2][2]) {
        const double s = std::sqrt(1 + d[1][1] - d[0][0] - d[2][2]) * 2;
        w = (d[0][2] - d[2][0]) / s; x = (d[0][1] + d[1][0]) / s; y = s / 4; z = (d[1][2] + d[2][1]) / s;
    } else {
        const double s = std::sqrt(1 + d[2][2] - d[0][0] - d[1][1]) * 2;
        w = (d[1][0] - d[0][1]) / s; x = (d[0][2] + d[2][0]) / s; y = (d[1][2] + d[2][1]) / s; z = s / 4;
    }
    if (w < 0) { w = -w; x = -x; y = -y; z = -z; }
    const double n = std::sqrt(x * x + y * y + z * z);
    out.angle = 2 * std::atan2(n, w);
    if (n > 1e-12) { out.ax = x / n; out.ay = y / n; out.az = z / n; }
    else { out.ax = 0; out.ay = 1; out.az = 0; }
    return true;
}

M4 rotation_matrix(const Rotation& r, double t) {
    const double a = r.angle * t, c = std::cos(a), s = std::sin(a), C = 1 - c, x = r.ax, y = r.ay, z = r.az;
    M4 m = identity();
    m[0][0] = c + x * x * C; m[0][1] = x * y * C - z * s; m[0][2] = x * z * C + y * s;
    m[1][0] = y * x * C + z * s; m[1][1] = c + y * y * C; m[1][2] = y * z * C - x * s;
    m[2][0] = z * x * C - y * s; m[2][1] = z * y * C + x * s; m[2][2] = c + z * z * C;
    return m;
}

Step decompose(const M4& d) {
    Step step;
    if (!affine(d) || !rotation(d, step.rotation)) return step;
    step.valid = true;
    step.tx = d[0][3]; step.ty = d[1][3]; step.tz = d[2][3];
    return step;
}

M4 power(const Step& step, double t) {
    M4 m = rotation_matrix(step.rotation, t);
    m[0][3] = step.tx * t; m[1][3] = step.ty * t; m[2][3] = step.tz * t;
    return m;
}

double translation_length(const Step& step) {
    return std::sqrt(step.tx * step.tx + step.ty * step.ty + step.tz * step.tz);
}

Result interpolate_affine(const M4& a, const M4& b, double t, M4& out, Step* used) {
    if (a == b) { out = a; return Result::same; }
    M4 ai;
    if (!affine(a) || !affine(b) || !invert(a, ai)) { out = lerp(a, b, t); return Result::lerp; }
    const auto d = decompose(multiply(b, ai));
    if (!d.valid) { out = lerp(a, b, t); return Result::lerp; }
    if (d.rotation.angle > limits.max_angle || translation_length(d) > limits.max_translation) { out = a; return Result::reject; }
    if (used) *used = d;
    out = multiply(power(d, t), a);
    return Result::rigid;
}

// ---------------------------------------------------------------- blending
namespace {
// A unit direction (a light): normalized lerp; anything else a plain lerp.
void blend_direction(float* reg4, const float* b4, double t, Counters* counters) {
    if (std::equal(reg4, reg4 + 4, b4)) return;
    const double la = std::sqrt(double(reg4[0]) * reg4[0] + double(reg4[1]) * reg4[1] + double(reg4[2]) * reg4[2]);
    const double lb = std::sqrt(double(b4[0]) * b4[0] + double(b4[1]) * b4[1] + double(b4[2]) * b4[2]);
    if (std::abs(la - 1) < 0.02 && std::abs(lb - 1) < 0.02) {
        double v[3], n = 0;
        for (int i = 0; i < 3; ++i) { v[i] = reg4[i] + t * (b4[i] - reg4[i]); n += v[i] * v[i]; }
        n = std::sqrt(n);
        if (n < 1e-9) return;
        for (int i = 0; i < 3; ++i) reg4[i] = float(v[i] / n);
        reg4[3] = float(reg4[3] + t * (b4[3] - reg4[3]));
        if (counters) counters->add("dir_nlerp");
    } else {
        for (int i = 0; i < 4; ++i) reg4[i] = float(reg4[i] + t * (b4[i] - reg4[i]));
        if (counters) counters->add("dir_lerp");
    }
}
}

void blend_draw(const Constants* vertex, const Constants* pixel, const float* a_vertex, const float* a_pixel,
                const float* b_vertex, const float* b_pixel, const FrameContext& context, double t, uint32_t mask,
                float* out_vertex, float* out_pixel, Counters* counters) {
    (void)a_pixel;
    const auto count = [&](const char* name, uint64_t n = 1) { if (counters) counters->add(name, n); };
    if (!vertex) { count("draw_no_vs_table"); return; }
    if (mask & naive) {
        for (int bank = 0; bank < 2; ++bank) {
            const Constants* table = bank ? pixel : vertex;
            if (!table) continue;
            float* out = bank ? out_pixel : out_vertex;
            const float* b = bank ? b_pixel : b_vertex;
            for (const auto& e : *table)
                for (uint32_t i = 4u * e.first; i < 4u * (e.first + e.count); ++i) out[i] = float(out[i] + t * (b[i] - out[i]));
        }
        count("naive_draw");
        return;
    }
    // The model-view matrix first: the projection and normals follow it.
    std::optional<M4> mv_a, mv_b, mv_t;
    Result mv_result = Result::same;
    for (const auto& e : *vertex) {
        if (e.rule != Rule::model_view || e.count < 3) continue;
        const uint32_t rows = std::min<uint32_t>(e.count, 4);
        const auto A = load(a_vertex, e.first, rows), B = load(b_vertex, e.first, rows);
        M4 out;
        mv_result = interpolate_affine(A, B, t, out);
        count(mv_result == Result::same ? "mv_same" : mv_result == Result::rigid ? "mv_rigid"
              : mv_result == Result::lerp ? "mv_lerp_fallback" : "mv_reject");
        mv_a = A; mv_b = B; mv_t = out;
        store(out_vertex, e.first, rows, out);
    }
    // 0: the bone's own step, 1: the body's (an outlier), 2: kept as in N.
    std::vector<int> bone_choice;
    std::optional<Step> bone_root;
    for (const auto& e : *vertex) {
        if (e.rule == Rule::normal && e.count >= 3) {
            const auto A = load(a_vertex, e.first, 3, 3), B = load(b_vertex, e.first, 3, 3);
            M4 out;
            if (mv_result == Result::reject) continue;
            const auto result = interpolate_affine(A, B, t, out);
            if (result == Result::reject) continue;
            if (result == Result::lerp) count("normal_lerp_fallback");
            store(out_vertex, e.first, 3, out, 3);
        } else if (e.rule == Rule::bones && e.count >= 4) {
            if (mask & no_bones) { count("bones_kept"); continue; }
            const uint32_t n = e.count / 4;
            std::vector<Step> steps(n);
            std::vector<bool> ok(n, false);
            std::vector<M4> As(n), Bs(n);
            for (uint32_t k = 0; k < n; ++k) {
                As[k] = load(a_vertex, e.first + 4 * k, 4);
                Bs[k] = load(b_vertex, e.first + 4 * k, 4);
                M4 ai;
                if (affine(As[k]) && affine(Bs[k]) && invert(As[k], ai)) {
                    steps[k] = decompose(multiply(Bs[k], ai));
                    ok[k] = steps[k].valid;
                }
            }
            // The body's step: the bone whose step is closest to all the others'.
            int median = -1;
            double best = 1e300;
            for (uint32_t i = 0; i < n; ++i) {
                if (!ok[i]) continue;
                double s = 0;
                for (uint32_t j = 0; j < n; ++j)
                    if (ok[j]) s += std::hypot(steps[i].tx - steps[j].tx, steps[i].ty - steps[j].ty, steps[i].tz - steps[j].tz);
                if (s < best) { best = s; median = int(i); }
            }
            bone_choice.assign(n, 2);
            if (median < 0 || steps[median].rotation.angle > limits.max_angle ||
                translation_length(steps[median]) > limits.max_translation) {
                count("bones_palette_kept", n);
                continue;
            }
            bone_root = steps[median];
            // His relative rule: a bone is an outlier only when its own origin
            // moves far beyond the palette's median (a reordered palette slot,
            // a teleport) or it turns away from the body by more than
            // bone_angle. Comparing view-space steps against an absolute 0.35
            // (bones_v1) flagged ordinary limbs whenever the camera moved.
            std::vector<double> moved(n, 0);
            double median_move = 0;
            if (!(mask & bones_v1)) {
                std::vector<double> valid;
                for (uint32_t k = 0; k < n; ++k)
                    if (ok[k]) {
                        moved[k] = std::hypot(Bs[k][0][3] - As[k][0][3], Bs[k][1][3] - As[k][1][3], Bs[k][2][3] - As[k][2][3]);
                        valid.push_back(moved[k]);
                    }
                if (!valid.empty()) {
                    std::nth_element(valid.begin(), valid.begin() + valid.size() / 2, valid.end());
                    median_move = valid[valid.size() / 2];
                }
            }
            for (uint32_t k = 0; k < n; ++k) {
                if (!ok[k]) { count("bone_not_rigid"); continue; }
                const bool turned = std::abs(steps[k].rotation.angle - steps[median].rotation.angle) > limits.bone_angle ||
                                    steps[k].rotation.angle > limits.max_angle;
                const bool outlier = (mask & bones_v1)
                    ? turned || std::hypot(steps[k].tx - steps[median].tx, steps[k].ty - steps[median].ty,
                                           steps[k].tz - steps[median].tz) > limits.bone_translation
                    : turned || moved[k] > limits.bone_step_factor * median_move + limits.bone_step_floor;
                bone_choice[k] = outlier ? 1 : 0;
                count(outlier ? "bone_outlier_root" : "bone_rigid");
                store(out_vertex, e.first + 4 * k, 4, multiply(power(outlier ? steps[median] : steps[k], t), As[k]));
            }
        }
    }
    for (const auto& e : *vertex) {
        if (e.rule != Rule::bone_normals || e.count < 3 || (mask & no_bones)) continue;
        const uint32_t n = e.count / 3;
        for (uint32_t k = 0; k < n; ++k) {
            const auto A = load(a_vertex, e.first + 3 * k, 3, 3), B = load(b_vertex, e.first + 3 * k, 3, 3);
            M4 out;
            const int choice = k < bone_choice.size() ? bone_choice[k] : 0;
            if (choice == 2) continue;
            if (choice == 1 && bone_root) {
                store(out_vertex, e.first + 3 * k, 3, multiply(rotation_matrix(bone_root->rotation, t), A), 3);
                continue;
            }
            if (interpolate_affine(A, B, t, out) != Result::reject) store(out_vertex, e.first + 3 * k, 3, out, 3);
        }
    }
    for (const auto& e : *vertex) {
        if (e.rule != Rule::projection || e.count < 4) continue;
        const auto A = load(a_vertex, e.first, 4), B = load(b_vertex, e.first, 4);
        if (A == B) { count("proj_same"); continue; }
        if (mask & projection_lerp) { store(out_vertex, e.first, 4, lerp(A, B, t)); count("proj_lerp_forced"); continue; }
        // The draw's own projection: MVP * MV^-1 of each frame, blended,
        // times the blended model-view.
        if (mv_a && mv_b && mv_t) {
            if (mv_result == Result::reject) { count("proj_reject"); continue; }
            M4 ai, bi;
            if (invert(*mv_a, ai) && invert(*mv_b, bi)) {
                const auto pa = multiply(A, ai), pb = multiply(B, bi);
                store(out_vertex, e.first, 4, multiply((mask & no_projection_blend) ? pa : lerp(pa, pb, t), *mv_t));
                count("proj_draw_P");
                continue;
            }
        }
        // No model-view: through the frame's projection.
        if (context.pa_valid && context.pb_valid) {
            M4 pai, pbi;
            if (invert(context.pa, pai) && invert(context.pb, pbi)) {
                const auto XA = multiply(pai, A), XB = multiply(pbi, B);
                M4 out;
                Rotation r;
                if (affine(XA) && affine(XB) && rotation(XA, r)) {
                    const auto result = interpolate_affine(XA, XB, t, out);
                    if (result == Result::reject) { count("proj_reject"); continue; }
                    if (result != Result::lerp) {
                        store(out_vertex, e.first, 4, multiply(lerp(context.pa, context.pb, t), out));
                        count("proj_frame_P");
                        continue;
                    }
                }
            }
        }
        store(out_vertex, e.first, 4, lerp(A, B, t));
        count("proj_lerp_fallback");
    }
    for (int bank = 0; bank < 2; ++bank) {
        const Constants* table = bank ? pixel : vertex;
        if (!table) continue;
        float* out = bank ? out_pixel : out_vertex;
        const float* b = bank ? b_pixel : b_vertex;
        for (const auto& e : *table) {
            const uint32_t end = e.first + e.count;
            if (e.rule == Rule::direction) {
                if (mask & no_directions) { count("dir_kept"); continue; }
                for (uint32_t g = e.first; g < end; ++g) blend_direction(&out[4 * g], b + 4 * g, t, counters);
            } else if (e.rule == Rule::texture_matrix) {
                if (mask & no_texture_matrix) { count("texmat_kept"); continue; }
                for (uint32_t i = 4 * e.first; i < 4 * end; ++i) {
                    double d = double(b[i]) - out[i];
                    if (d == 0) continue;
                    // A scroll that wrapped (0.9 to 0.1) goes on the short way.
                    if (std::abs(d) > 0.5) {
                        const double wrapped = d - std::round(d);
                        if (std::abs(wrapped) < 0.25) { d = wrapped; count("texmat_wrap"); }
                        else { count("texmat_jump_kept"); continue; }
                    }
                    out[i] = float(out[i] + t * d);
                }
            } else if (e.rule == Rule::scalar) {
                for (uint32_t i = 4 * e.first; i < 4 * end; ++i) out[i] = float(out[i] + t * (b[i] - out[i]));
            }
        }
    }
}

void take_next_draw(const Constants* vertex, const FrameContext& context, double t, float* out_vertex, Counters* counters) {
    const auto count = [&](const char* name) { if (counters) counters->add(name); };
    if (!vertex || !context.camera.valid) { count("take_next_plain"); return; }
    M4 full_inverse;
    if (!invert(power(context.camera, 1), full_inverse)) { count("take_next_plain"); return; }
    const M4 back = multiply(power(context.camera, t), full_inverse);  // N+1's camera moved back to the blended one
    const M4 back_rotation = rotation_matrix(context.camera.rotation, t - 1);
    std::optional<M4> mv_b, mv_t;
    for (const auto& e : *vertex) {
        if (e.rule != Rule::model_view || e.count < 3) continue;
        const uint32_t rows = std::min<uint32_t>(e.count, 4);
        const auto B = load(out_vertex, e.first, rows);
        if (!affine(B)) continue;
        mv_b = B;
        mv_t = multiply(back, B);
        store(out_vertex, e.first, rows, *mv_t);
        count("take_next_mv");
    }
    for (const auto& e : *vertex) {
        if (e.rule == Rule::normal && e.count >= 3 && mv_t) {
            store(out_vertex, e.first, 3, multiply(back_rotation, load(out_vertex, e.first, 3, 3)), 3);
        } else if (e.rule == Rule::bones && e.count >= 4) {
            for (uint32_t k = 0; k < e.count / 4; ++k) {
                const auto B = load(out_vertex, e.first + 4 * k, 4);
                if (affine(B)) store(out_vertex, e.first + 4 * k, 4, multiply(back, B));
            }
        } else if (e.rule == Rule::bone_normals && e.count >= 3) {
            for (uint32_t k = 0; k < e.count / 3; ++k)
                store(out_vertex, e.first + 3 * k, 3, multiply(back_rotation, load(out_vertex, e.first + 3 * k, 3, 3)), 3);
        } else if (e.rule == Rule::direction) {
            for (uint32_t g = e.first; g < e.first + e.count; ++g) {
                float* r = &out_vertex[4 * g];
                const double l = std::sqrt(double(r[0]) * r[0] + double(r[1]) * r[1] + double(r[2]) * r[2]);
                if (std::abs(l - 1) > 0.02) continue;
                const double v[3] = {r[0], r[1], r[2]};
                for (int i = 0; i < 3; ++i)
                    r[i] = float(back_rotation[i][0] * v[0] + back_rotation[i][1] * v[1] + back_rotation[i][2] * v[2]);
            }
        }
    }
    const M4 projection = context.pa_valid && context.pb_valid ? lerp(context.pa, context.pb, t) : context.pb;
    for (const auto& e : *vertex) {
        if (e.rule != Rule::projection || e.count < 4) continue;
        const auto B = load(out_vertex, e.first, 4);
        if (affine(B)) { count("take_next_ortho"); continue; }  // the HUD, in screen space: N+1 as it is
        if (mv_b && mv_t) {
            M4 bi;
            if (!invert(*mv_b, bi)) continue;
            auto P = multiply(B, bi);
            if (context.pb_valid) {
                double difference = 0;
                for (int i = 0; i < 4; ++i)
                    for (int j = 0; j < 4; ++j) difference = std::max(difference, std::abs(P[i][j] - context.pb[i][j]));
                if (difference < 1e-3) P = projection;
            }
            store(out_vertex, e.first, 4, multiply(P, *mv_t));
            count("take_next_proj_mv");
            continue;
        }
        if (!context.pb_valid) continue;
        M4 pbi;
        if (!invert(context.pb, pbi)) continue;
        store(out_vertex, e.first, 4, multiply(projection, multiply(back, multiply(pbi, B))));
        count("take_next_proj_frame");
    }
}

// ---------------------------------------------------------------- fallback policy
const char* reason_name(Reason reason) {
    static constexpr const char* names[] = {"blend", "no_previous", "resized", "pairing", "camera_cut",
                                            "camera_accel", "fov_accel", "not_racing"};
    return size_t(reason) < std::size(names) ? names[size_t(reason)] : "?";
}

Reason decide_live(const Summary& a, const Summary& b, bool racing_a, bool racing_b, bool menus, bool fallback,
                   bool paused, const Thresholds& thresholds) {
    if (paused || (!menus && !(racing_a && racing_b))) return Reason::not_racing;
    return fallback ? decide(a, b, thresholds) : (b.has_previous ? Reason::blend : Reason::no_previous);
}

Reason decide(const Summary& a, const Summary& b, const Thresholds& th) {
    if (!b.has_previous) return Reason::no_previous;
    if (b.resized) return Reason::resized;
    if (b.pair_rate < th.min_pair_rate) return Reason::pairing;
    if (b.camera.valid && b.camera.votes >= th.min_votes &&
        (b.camera.angle_degrees() > th.max_cut_degrees || translation_length(b.camera.step) > th.max_cut_translation))
        return Reason::camera_cut;
    if (a.camera.valid && b.camera.valid && a.camera.votes >= th.min_votes && b.camera.votes >= th.min_votes) {
        // The camera's step changed: its rotation (rb * ra^T) or its translation.
        const auto ra = rotation_matrix(a.camera.step.rotation, 1), rb = rotation_matrix(b.camera.step.rotation, 1);
        M4 ra_t = identity();
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) ra_t[i][j] = ra[j][i];
        Rotation relative;
        if (rotation(multiply(rb, ra_t), relative) && relative.angle * 57.29577951308232 > th.max_rotation_acceleration)
            return Reason::camera_acceleration;
        const double dt = std::hypot(b.camera.step.tx - a.camera.step.tx, b.camera.step.ty - a.camera.step.ty,
                                     b.camera.step.tz - a.camera.step.tz);
        if (dt > th.max_translation_acceleration +
                     th.max_translation_acceleration_relative *
                         std::max(translation_length(a.camera.step), translation_length(b.camera.step)))
            return Reason::camera_acceleration;
    }
    if (a.projection_valid && b.projection_valid && a.previous_projection_valid && a.previous_p11 != 0 && a.p11 != 0) {
        const double r1 = a.p11 / a.previous_p11 - 1, r2 = b.p11 / a.p11 - 1;
        if (std::abs(r2 - r1) > th.max_projection_acceleration) return Reason::zoom_acceleration;
    }
    return Reason::blend;
}

std::pair<M4, size_t> most_common(const std::vector<M4>& matrices, double q) {
    using Key = std::array<long long, 16>;
    struct KeyHash {
        size_t operator()(const Key& k) const noexcept {
            uint64_t h = 1469598103934665603ull;
            for (long long v : k) h = (h ^ uint64_t(v)) * 1099511628211ull;
            return size_t(h);
        }
    };
    std::unordered_map<Key, std::pair<M4, size_t>, KeyHash> clusters;
    clusters.reserve(matrices.size() * 2);
    for (const auto& m : matrices) {
        Key k;
        for (int i = 0; i < 16; ++i) k[i] = std::llround(m[i / 4][i % 4] / q);
        auto& entry = clusters[k];
        if (!entry.second) entry.first = m;
        ++entry.second;
    }
    // Ties go to the smallest quantized key (his std::map order).
    std::pair<M4, size_t> best{identity(), 0};
    Key best_key{};
    for (const auto& [k, v] : clusters)
        if (v.second > best.second || (v.second == best.second && k < best_key)) { best = v; best_key = k; }
    return best;
}
}
