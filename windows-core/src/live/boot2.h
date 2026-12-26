// SPDX-License-Identifier: GPL-3.0-or-later
// BOOT2 necessary set: keys first used before the first race, in first-use order (pipeline-cache/boot2-order.log,
// derived by tools/boot2_order.py from a CORE_LIVE_PSO_RECORD log). The file uses the recorder line format behind a
// "# sfr boot2 order v1 ... head=<n>" header; each line is validated by the manifest's own recorder parser.
#pragma once
#include "../boot2_state.h"
#include "l4b.h"
#include "pso_manifest.h"
#include <algorithm>
#include <charconv>
#include <cstring>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace core::live {
struct BootOrderEntry {
    uint64_t frame = 0;
    bool copy = false;
    PipelineKey key{};
    CopyKey copy_key{};
};
struct BootOrder {
    std::vector<BootOrderEntry> entries;  // first-use order, no duplicates
    size_t head = 0;                      // through the first movie frames (informative: see boot_split)
    uint64_t first_race_frame = 0, movie_frame = 0;
};
inline uint64_t boot_order_field(std::string_view line, std::string_view name) {
    const auto at = line.find(name);
    require(at != line.npos, "boot2 order header field");
    const auto value = line.substr(at + name.size());
    uint64_t out = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), out);
    require(error == std::errc{} && (end == value.data() + value.size() || *end == ' '), "boot2 order header value");
    return out;
}
inline BootOrder parse_boot_order(std::string_view text) {
    BootOrder out;
    std::istringstream lines{std::string(text)};
    std::string line;
    bool header = false;
    uint64_t previous = 0;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.starts_with("# sfr boot2 order v1 ")) {
            require(!header, "boot2 order duplicate header");
            header = true;
            out.first_race_frame = boot_order_field(line, "first_race_frame=");
            out.movie_frame = boot_order_field(line, "movie_frame=");
            out.head = size_t(boot_order_field(line, "head="));
            continue;
        }
        if (line.empty() || line[0] == '#') continue;
        require(header, "boot2 order header missing");
        const auto parsed = parse_pso_log(line + "\n");  // validates the key exactly as the manifest does
        require(parsed.keys.size() + parsed.copies.size() == 1, "boot2 order line");
        BootOrderEntry e;
        e.frame = boot_order_field(line, "frame=");
        require(e.frame >= previous, "boot2 order is not sorted by first use");
        previous = e.frame;
        if (!parsed.keys.empty()) e.key = *parsed.keys.begin();
        else { e.copy = true; e.copy_key = *parsed.copies.begin(); }
        const bool duplicate = std::any_of(out.entries.begin(), out.entries.end(), [&](const BootOrderEntry& o) {
            return o.copy == e.copy && (e.copy ? o.copy_key == e.copy_key : !std::memcmp(&o.key, &e.key, sizeof(e.key)));
        });
        require(!duplicate, "boot2 order duplicate entry");
        out.entries.push_back(e);
    }
    require(header, "boot2 order header missing");
    require(out.head <= out.entries.size(), "boot2 order head exceeds entries");
    return out;
}
inline BootOrder read_boot_order(const std::filesystem::path& path) {
    const auto bytes = read_pso_file(path, 16u << 20);
    return parse_boot_order({reinterpret_cast<const char*>(bytes.data()), bytes.size()});
}
// Keeps only entries the loaded manifest lists (the order ranks manifest keys; it never adds keys of its own), with
// the head shrunk accordingly. An empty result means the order does not describe this manifest: boot is unchanged.
template <class Listed> BootOrder boot_order_filter(const BootOrder& order, Listed listed) {
    BootOrder out; out.first_race_frame = order.first_race_frame; out.movie_frame = order.movie_frame;
    for (size_t i = 0; i < order.entries.size(); ++i) {
        if (!listed(order.entries[i])) continue;
        out.entries.push_back(order.entries[i]);
        if (i < order.head) ++out.head;
    }
    return out;
}
// What boot waits for and what follows right after it, ahead of the warm backlog.
struct BootSplit {
    std::vector<BootOrderEntry> wait, tail;
};
// Boot waits until the opening movie can play (the order file's head); the tail, up to the menus, compiles while it
// plays and skipping it stays locked until that is done (user's decision, 2026-11-02). CORE_BOOT2_HEAD=<n> sets another
// head, "off" waits for the whole necessary set before the movie (B10's earlier default).
// The first launch compiles everything before the opening movie, so nothing competes with it while it plays (the
// user's decision, 2026-11-03: compiling during the movie made it visibly choppy). CORE_BOOT2_WAIT=head, or
// CORE_BOOT2_HEAD, brings back the wait for the order's head with the rest compiling during the movie.
inline bool boot2_wait_all() {
    const auto* head = std::getenv("CORE_BOOT2_HEAD");
    if (head && *head) return false;
    const auto* wait = std::getenv("CORE_BOOT2_WAIT");
    return !wait || std::string_view(wait) != "head";
}
inline std::optional<size_t> boot2_head_config(size_t order_head) {
    const auto* value = std::getenv("CORE_BOOT2_HEAD");
    if (!value || !*value) return order_head;
    if (std::string_view(value) == "off") return std::nullopt;
    return size_t(pso_number(value, "CORE_BOOT2_HEAD", 1u << 24));
}
inline BootSplit boot_split(const BootOrder& order, uint32_t flags, std::optional<size_t> head_override = std::nullopt) {
    BootSplit out;
    if (!(flags & boot2::necessary)) return out;
    const size_t head = (flags & boot2::movie_hold) && head_override ? (std::min)(*head_override, order.entries.size()) : order.entries.size();
    out.wait.assign(order.entries.begin(), order.entries.begin() + ptrdiff_t(head));
    out.tail.assign(order.entries.begin() + ptrdiff_t(head), order.entries.end());
    return out;
}
}  // namespace core::live
