// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "commands.h"
#include "../diagnostics.h"
#include <array>
#include <bit>
#include <cstdio>
#include <map>
#include <string>
#include <utility>

namespace core::live {
class ClearDiagnostics {
    struct Frame {
        std::map<uint32_t, std::array<uint64_t, 4>> colors;
        uint64_t calls{}, unsupported{};
    } current_, last_;
    uint64_t first_frames_, last_frame_{}, total_{};
    mutable uint64_t logged_frame_{};
    unsigned warnings_{};
    void log(const char* boundary) const {
        if (!last_frame_ || logged_frame_ == last_frame_) return;
        std::string histogram;
        for (const auto& [argb, counts] : last_.colors) {
            char entry[160];
            std::snprintf(entry, sizeof(entry), "%s0x%08X:nc%llu/fc%llu/nd%llu/fd%llu",
                histogram.empty() ? "" : ",", argb, counts[0], counts[1], counts[2], counts[3]);
            histogram += entry;
        }
        diagnostic_log("LIVE_CLEAR frame=%llu boundary=%s calls=%llu unsupported_clear_targets=%llu argb=[%s]\n",
            last_frame_, boundary, last_.calls, last_.unsupported, histogram.c_str());
        logged_frame_ = last_frame_;
    }
public:
    explicit ClearDiagnostics(uint64_t first_frames = 120) : first_frames_(first_frames) {}
    void clear(uint64_t frame, const Clear& clear) {
        const auto native_colors = std::popcount(clear.native_targets & 15u);
        const auto foreign_colors = std::popcount(clear.foreign_targets & 15u);
        const bool native_depth = (clear.native_targets & 0x30) != 0;
        const bool foreign_depth = (clear.foreign_targets & 0x30) != 0;
        auto& counts = current_.colors[clear.color];
        counts[0] += native_colors; counts[1] += foreign_colors;
        counts[2] += native_depth; counts[3] += foreign_depth;
        ++current_.calls;
        const auto unsupported = foreign_colors + unsigned(foreign_depth);
        current_.unsupported += unsupported; total_ += unsupported;
        if (unsupported && warnings_ < 8) {
            ++warnings_;
            diagnostic_log("LIVE unsupported-clear-target frame=%llu count=%u (L3)\n", frame, unsupported);
        }
    }
    uint64_t frame_unsupported() const { return current_.unsupported; }
    uint64_t total_unsupported() const { return total_; }
    void end_frame(uint64_t frame, bool window_begin = false) {
        last_ = std::move(current_); current_ = {};
        last_frame_ = frame;
        if (frame <= first_frames_ || window_begin) log(window_begin ? "begin" : "sample");
    }
    void window_end(uint64_t frame) const {
        if (frame == last_frame_) log("end");
    }
};
}
