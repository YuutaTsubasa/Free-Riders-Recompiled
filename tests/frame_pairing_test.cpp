#include "frame_pairing.h"
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace {
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }

void put_be32(std::vector<uint8_t>& data, size_t at, uint32_t value) {
    if (data.size() < at + 4) data.resize(at + 4);
    for (int b = 0; b < 4; ++b) data[at + b] = uint8_t(value >> (24 - 8 * b));
}
void put_be16(std::vector<uint8_t>& data, size_t at, uint16_t value) {
    if (data.size() < at + 2) data.resize(at + 2);
    data[at] = uint8_t(value >> 8);
    data[at + 1] = uint8_t(value);
}

struct Entry { const char* name; uint16_t set, first, count; };
// A container whose constant table (at +0x40, its size word first) holds these.
std::vector<uint8_t> container(const std::vector<Entry>& entries) {
    constexpr uint32_t table_word = 0x40, table = table_word + 4, info = 0x20;
    std::vector<uint8_t> data(0x200, 0);
    put_be32(data, 0x10, table_word);
    put_be32(data, table + 12, uint32_t(entries.size()));
    put_be32(data, table + 16, info);
    uint32_t names = info + uint32_t(entries.size()) * 20;
    for (size_t i = 0; i < entries.size(); ++i) {
        const size_t at = table + info + i * 20;
        put_be32(data, at, names);
        put_be16(data, at + 4, entries[i].set);
        put_be16(data, at + 6, entries[i].first);
        put_be16(data, at + 8, entries[i].count);
        for (const char* c = entries[i].name; *c; ++c) data.at(table + names++) = uint8_t(*c);
        data.at(table + names++) = 0;
    }
    return data;
}

void names_give_rules() {
    using sfr::interp::Rule;
    const auto data = container({{"u_ModelViewMatrix", 2, 0, 4}, {"u_ModelViewBoneMatrix", 2, 8, 120},
                                 {"g_sampler", 3, 0, 1}, {"u_Other", 2, 250, 20}});
    const auto constants = sfr::interp::shader_constants(data);
    require(constants && constants->size() == 3, "float4 constants only");
    require((*constants)[0].name == "u_ModelViewMatrix" && (*constants)[0].rule == Rule::model_view, "model view");
    require((*constants)[1].first == 8 && (*constants)[1].count == 120 && (*constants)[1].rule == Rule::bones, "bones");
    require((*constants)[2].count == 6 && (*constants)[2].rule == Rule::keep, "clamped to the register file");
    const auto mask = sfr::interp::rule_mask(*constants);
    require(mask == (sfr::interp::rule_bit(Rule::model_view) | sfr::interp::rule_bit(Rule::bones) |
                     sfr::interp::rule_bit(Rule::keep)), "mask");
    require(sfr::interp::rule_for("gWvpMtx") == Rule::projection, "his projection name");
    require(!sfr::interp::shader_constants(std::vector<uint8_t>(8)), "a short container has no table");
}

void kth_draw_of_a_key_pairs() {
    using sfr::interp::DrawKey;
    const DrawKey x{1, 2, 3, 4, 4, 30, 0}, y{1, 2, 3, 4, 4, 60, 0}, z{9, 9, 9, 9, 4, 3, 0};
    const std::vector<DrawKey> a{x, y, x, z}, b{y, x, x, x};
    const auto pairs = sfr::interp::pair_draws(a, b);
    require(pairs == std::vector<int>({1, 0, 2, -1}), "k-th of each key, a key absent from b unpaired");
}

void race_gate_reads_the_controller() {
    std::map<uint64_t, uint32_t> words;
    const auto read = [&](uint64_t address, uint32_t) -> std::optional<uint32_t> {
        const auto found = words.find(address);
        if (found == words.end()) return std::nullopt;
        return found->second;
    };
    require(!sfr::interp::race_running(read), "unreadable: not running");
    words[0x83E52F8C] = 0x40000000;
    words[0x40000000 + 80] = 0x40001000;
    words[0x40001000 + 8] = 11;
    words[0x40001000 + 2088] = 0;
    require(sfr::interp::race_running(read), "running, no pause owner");
    words[0x40001000 + 2088] = 0x40002000;
    words[0x40002000 + 123] = 1;
    require(!sfr::interp::race_running(read), "paused");
    words[0x40002000 + 123] = 0;
    require(sfr::interp::race_running(read), "pause owner present but not held");
    words[0x40001000 + 8] = 12;
    require(!sfr::interp::race_running(read), "results");
}

void windows_report_pair_rates() {
    using sfr::interp::DrawKey;
    sfr::interp::FramePairing pairing(3);
    std::ostringstream log;
    const DrawKey a{1, 0, 0, 0, 4, 3, 0}, b{2, 0, 0, 0, 4, 3, 0};
    const auto view = sfr::interp::rule_bit(sfr::interp::Rule::model_view);
    pairing.draw(a, view);  // a menu frame: not counted, and not paired with
    pairing.present(false, log);
    pairing.draw(a, view);
    pairing.draw(b, 0);
    pairing.present(true, log);
    pairing.draw(a, view);
    pairing.draw(b, 0);
    pairing.present(true, log);
    pairing.draw(a, view);  // b went away: still all of a pairs, and half of
    pairing.present(true, log);  // the frame before
    const auto line = log.str();
    require(line.find("INTERP_PAIRING frames=3 measured=2 draws=1") == 0, line.c_str());
    require(line.find("pair_rate=0.7500 lowest=0.5000 below_95=1 with_view=0.6000") != std::string::npos, line.c_str());
    // decide() on each race frame: the first has none before it, then one
    // pairs fully (no camera known: blend) and one pairs half.
    require(line.find("INTERP_DECIDE frames=3 blend=1 no_previous=1 resized=0 pairing=1 camera_cut=0") != std::string::npos,
            line.c_str());
}
}

int main() {
    try {
        names_give_rules();
        kth_draw_of_a_key_pairs();
        race_gate_reads_the_controller();
        windows_report_pair_rates();
    } catch (const std::exception& error) {
        std::cerr << "frame pairing check failed: " << error.what() << '\n';
        return 1;
    }
    std::cout << "Frame pairing checks passed\n";
}
