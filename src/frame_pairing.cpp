#include "frame_pairing.h"
#include "frame_blend.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iomanip>

namespace sfr::interp {
namespace {
uint32_t be32(std::span<const uint8_t> data, size_t at) {
    return uint32_t(data[at]) << 24 | uint32_t(data[at + 1]) << 16 | uint32_t(data[at + 2]) << 8 | data[at + 3];
}
uint16_t be16(std::span<const uint8_t> data, size_t at) { return uint16_t(data[at] << 8 | data[at + 1]); }
}

Rule rule_for(std::string_view name) {
    if (name == "u_ModelViewMatrix") return Rule::model_view;
    if (name == "u_NormalMatrix") return Rule::normal;
    if (name == "u_ModelViewProjectionMatrix" || name == "gWvpMtx") return Rule::projection;
    if (name == "u_ModelViewBoneMatrix") return Rule::bones;
    if (name == "u_ModelViewBoneNormalMatrix") return Rule::bone_normals;
    if (name == "g_olsSunDir" || name == "u_LightSource" || name == "g_hlGroundUp") return Rule::direction;
    if (name == "u_TextureMatrix") return Rule::texture_matrix;
    if (name == "u_TexBaseAlpha") return Rule::scalar;
    return Rule::keep;
}

std::optional<std::vector<Constant>> shader_constants(std::span<const uint8_t> container) {
    const auto readable = [&](size_t at, size_t bytes) { return at <= container.size() && bytes <= container.size() - at; };
    // The constant table (ShaderContainer +0x10): a size word, then
    // D3DXSHADER_CONSTANTTABLE, whose offsets count from its own start
    // (shader_constant_use.cpp reads the same table for its registers).
    if (!readable(0, 0x14) || !be32(container, 0x10)) return std::nullopt;
    const size_t table = size_t(be32(container, 0x10)) + 4;
    if (!readable(table, 24)) return std::nullopt;
    const uint32_t count = be32(container, table + 12);
    const size_t info = table + be32(container, table + 16);
    if (count > 4096 || !readable(info, size_t(count) * 20)) return std::nullopt;
    std::vector<Constant> constants;
    for (uint32_t i = 0; i < count; ++i) {
        const size_t at = info + size_t(i) * 20;  // D3DXSHADER_CONSTANTINFO
        if (be16(container, at + 4) != 2) continue;  // D3DXRS_FLOAT4
        const uint16_t first = be16(container, at + 6), registers = be16(container, at + 8);
        if (first >= 256 || !registers) continue;
        Constant constant;
        for (size_t c = table + be32(container, at); c < container.size() && container[c] && constant.name.size() < 128; ++c)
            constant.name.push_back(char(container[c]));
        constant.first = first;
        constant.count = uint16_t(std::min<uint32_t>(registers, 256u - first));
        constant.rule = rule_for(constant.name);
        constants.push_back(std::move(constant));
    }
    return constants;
}

uint16_t rule_mask(const std::vector<Constant>& constants) {
    uint16_t mask = 0;
    for (const auto& constant : constants) mask |= rule_bit(constant.rule);
    return mask;
}

size_t DrawKeyHash::operator()(const DrawKey& key) const noexcept {
    uint64_t h = key.source * 0x9E3779B97F4A7C15ull;
    for (uint32_t v : {key.function, key.caller, key.vertex_shader, key.pixel_shader, key.primitive, key.count})
        h = (h ^ v) * 0x100000001B3ull + (h >> 29);
    return size_t(h);
}

std::vector<int> pair_draws(std::span<const DrawKey> a, std::span<const DrawKey> b) {
    std::unordered_map<DrawKey, std::pair<std::vector<int>, size_t>, DrawKeyHash> seen;
    seen.reserve(b.size() * 2);
    for (int j = 0; j < int(b.size()); ++j) seen[b[j]].first.push_back(j);
    std::vector<int> pairs(a.size(), -1);
    for (size_t i = 0; i < a.size(); ++i) {
        const auto found = seen.find(a[i]);
        if (found == seen.end()) continue;
        auto& [list, used] = found->second;
        if (used < list.size()) pairs[i] = list[used];
        ++used;
    }
    return pairs;
}

MatrixRegisters matrix_registers(const std::vector<Constant>& constants) {
    MatrixRegisters registers;
    for (const auto& constant : constants) {
        if (constant.rule == Rule::model_view && constant.count >= 3 && registers.model_view < 0) {
            registers.model_view = int16_t(constant.first);
            registers.model_view_rows = int16_t(std::min<uint16_t>(constant.count, 4));
        } else if (constant.rule == Rule::projection && constant.count >= 4 && registers.projection < 0) {
            registers.projection = int16_t(constant.first);
        }
    }
    return registers;
}

DrawMatrices draw_matrices(const MatrixRegisters& registers, std::span<const uint8_t> vertex_constants) {
    DrawMatrices matrices;
    const auto read = [&](int first, int rows, std::array<float, 16>& out) {
        if (first < 0 || size_t(first + rows) * 16 > vertex_constants.size()) return false;
        out = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
        for (int i = 0; i < rows * 4; ++i) {
            const uint32_t word = be32(vertex_constants, size_t(first) * 16 + size_t(i) * 4);
            float value;
            std::memcpy(&value, &word, 4);
            out[size_t(i)] = value;
        }
        return true;
    };
    matrices.model_view = read(registers.model_view, registers.model_view_rows, matrices.mv);
    matrices.projection = read(registers.projection, 4, matrices.mvp);
    return matrices;
}

namespace {
M4 to_m4(const std::array<float, 16>& values) {
    M4 m;
    for (int i = 0; i < 16; ++i) m[i / 4][i % 4] = values[size_t(i)];
    return m;
}
// The frame's projection: the most common MVP * MV^-1 of its draws (his
// frame_projection).
std::pair<M4, size_t> frame_projection(const std::vector<DrawMatrices>& draws) {
    std::vector<M4> projections;
    for (const auto& d : draws) {
        if (!d.model_view || !d.projection) continue;
        const M4 mv = to_m4(d.mv);
        M4 inverse;
        if (!affine(mv) || !invert(mv, inverse)) continue;
        projections.push_back(multiply(to_m4(d.mvp), inverse));
    }
    return most_common(projections, 1e-4);
}
// The camera's step: the most common MV_b * MV_a^-1 of the paired draws
// (his camera_delta).
CameraStep camera_step(const std::vector<DrawMatrices>& a, const std::vector<DrawMatrices>& b, const std::vector<int>& pairs) {
    std::vector<M4> steps;
    for (size_t i = 0; i < a.size() && i < pairs.size(); ++i) {
        if (pairs[i] < 0 || !a[i].model_view || !b[size_t(pairs[i])].model_view) continue;
        const M4 ma = to_m4(a[i].mv), mb = to_m4(b[size_t(pairs[i])].mv);
        M4 inverse;
        if (!affine(ma) || !affine(mb) || !invert(ma, inverse)) continue;
        steps.push_back(multiply(mb, inverse));
    }
    const auto [m, votes] = most_common(steps, 1e-3);
    CameraStep camera;
    camera.step = decompose(m);
    camera.votes = votes;
    camera.valid = votes > 0 && camera.step.valid;
    return camera;
}
}

struct FramePairing::Step { Summary summary; };

void FramePairing::draw(const DrawKey& key, uint16_t rules, const DrawMatrices& matrices) {
    current_.push_back(key);
    current_matrices_.push_back(matrices);
    if (rules & (rule_bit(Rule::model_view) | rule_bit(Rule::projection))) ++current_view_;
    if (rules & rule_bit(Rule::bones)) ++current_bones_;
}

void FramePairing::present(bool racing, std::ostream& log) {
    if (racing) {
        auto& w = totals_;
        ++w.frames;
        w.draws += current_.size();
        w.with_view += current_view_;
        w.with_bones += current_bones_;
        // A pair rate needs a race frame before this one; an empty frame
        // (a skipped draw) has nothing to pair.
        // This frame's step from the one before, for decide().
        auto step = std::make_shared<Step>();
        auto& summary = step->summary;
        const auto [projection, projection_votes] = frame_projection(current_matrices_);
        summary.projection_valid = projection_votes > 0;
        summary.p11 = projection[1][1];
        if (previous_step_) {
            summary.previous_projection_valid = previous_step_->summary.projection_valid;
            summary.previous_p11 = previous_step_->summary.p11;
        }
        if (previous_racing_ && !previous_.empty()) {
            const auto pairs = pair_draws(previous_, current_);
            const auto paired = uint64_t(std::count_if(pairs.begin(), pairs.end(), [](int p) { return p >= 0; }));
            const double rate = double(paired) / double(previous_.size());
            summary.has_previous = true;
            summary.pair_rate = rate;
            summary.camera = camera_step(previous_matrices_, current_matrices_, pairs);
            ++w.pairs_measured;
            w.paired += paired;
            w.previous += previous_.size();
            w.lowest = std::min(w.lowest, rate);
            if (rate < 0.95) ++w.below_95;
            if (pairing_sites())
                for (size_t i = 0; i < pairs.size(); ++i)
                    if (pairs[i] < 0) ++unpaired_sites_[uint64_t(previous_[i].function) << 32 | previous_[i].caller];
        }
        const Reason reason = decide(previous_step_ ? previous_step_->summary : Summary{}, summary);
        ++w.reasons[std::min<size_t>(size_t(reason), w.reasons.size() - 1)];
        previous_step_ = std::move(step);
        if (w.frames >= window_) {
            log << "INTERP_PAIRING frames=" << w.frames << " measured=" << w.pairs_measured
                << " draws=" << (w.draws / w.frames) << std::fixed << std::setprecision(4)
                << " pair_rate=" << (w.previous ? double(w.paired) / double(w.previous) : 0.0)
                << " lowest=" << w.lowest << " below_95=" << w.below_95
                << " with_view=" << (w.draws ? double(w.with_view) / double(w.draws) : 0.0)
                << " with_bones=" << (w.draws ? double(w.with_bones) / double(w.draws) : 0.0)
                << std::defaultfloat << '\n';
            log << "INTERP_DECIDE frames=" << w.frames;
            for (size_t r = 0; r < size_t(Reason::not_racing); ++r) log << ' ' << reason_name(Reason(r)) << '=' << w.reasons[r];
            log << '\n';
            if (!unpaired_sites_.empty()) {
                std::vector<std::pair<uint64_t, uint64_t>> sites(unpaired_sites_.begin(), unpaired_sites_.end());
                std::sort(sites.begin(), sites.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
                log << "INTERP_UNPAIRED" << std::hex;
                for (size_t i = 0; i < sites.size() && i < 8; ++i)
                    log << " 0x" << uint32_t(sites[i].first >> 32) << "/0x" << uint32_t(sites[i].first) << '='
                        << std::dec << sites[i].second << std::hex;
                log << std::dec << '\n';
                unpaired_sites_.clear();
            }
            w = {};
        }
    }
    if (!racing) previous_step_.reset();
    previous_racing_ = racing;
    previous_.swap(current_);
    current_.clear();
    previous_matrices_.swap(current_matrices_);
    current_matrices_.clear();
    current_view_ = current_bones_ = 0;
}

bool pairing_enabled() {
    static const bool enabled = [] {
        const char* setting = std::getenv("SFR_INTERP_PAIRING");
        return setting && (*setting == '1' || *setting == '2');
    }();
    return enabled;
}

bool pairing_sites() {
    static const bool enabled = [] {
        const char* setting = std::getenv("SFR_INTERP_PAIRING");
        return setting && *setting == '2';
    }();
    return enabled;
}
}
