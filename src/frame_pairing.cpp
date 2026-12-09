#include "frame_pairing.h"
#include <algorithm>
#include <cstdlib>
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

void FramePairing::draw(const DrawKey& key, uint16_t rules) {
    current_.push_back(key);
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
        if (previous_racing_ && !previous_.empty()) {
            const auto pairs = pair_draws(previous_, current_);
            const auto paired = uint64_t(std::count_if(pairs.begin(), pairs.end(), [](int p) { return p >= 0; }));
            const double rate = double(paired) / double(previous_.size());
            ++w.pairs_measured;
            w.paired += paired;
            w.previous += previous_.size();
            w.lowest = std::min(w.lowest, rate);
            if (rate < 0.95) ++w.below_95;
            if (pairing_sites())
                for (size_t i = 0; i < pairs.size(); ++i)
                    if (pairs[i] < 0) ++unpaired_sites_[uint64_t(previous_[i].function) << 32 | previous_[i].caller];
        }
        if (w.frames >= window_) {
            log << "INTERP_PAIRING frames=" << w.frames << " measured=" << w.pairs_measured
                << " draws=" << (w.draws / w.frames) << std::fixed << std::setprecision(4)
                << " pair_rate=" << (w.previous ? double(w.paired) / double(w.previous) : 0.0)
                << " lowest=" << w.lowest << " below_95=" << w.below_95
                << " with_view=" << (w.draws ? double(w.with_view) / double(w.draws) : 0.0)
                << " with_bones=" << (w.draws ? double(w.with_bones) / double(w.draws) : 0.0)
                << std::defaultfloat << '\n';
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
    previous_racing_ = racing;
    previous_.swap(current_);
    current_.clear();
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
