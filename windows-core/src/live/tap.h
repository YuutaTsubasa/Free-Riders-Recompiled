// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device.h"
#include <fstream>
#include <set>
#include <string_view>

namespace core::live {
struct FrameSelection {
    std::filesystem::path directory;
    std::set<uint64_t> frames;
    explicit FrameSelection(std::string_view value,const char* setting="CORE_FRAME_DUMP");
};
enum class TapOp:uint32_t { recorder=1,clear,resize,end_frame,read,done,memory_lock,write };
struct TapEnd {uint64_t frame;uint32_t shown_width,shown_height,selected,width,height,reserved;};
class StreamTap {
    FrameSelection selection_;
    std::ofstream file_;
    bool finished_=false;
    void append(TapOp,std::span<const std::byte>);
public:
    StreamTap(std::string_view,const Options&);
    void record(const RecordedBatch&);
    void clear(const Clear&);
    void resize(uint32_t,uint32_t);
    void end(const TapEnd&);
    void finish(uint64_t frame);
    void read(uint32_t address,uint32_t length,std::span<const std::byte>,bool success);
    void memory_lock(uint32_t address,uint32_t length);
    void write(uint32_t address,uint64_t generation,std::span<const std::byte>);
};
// S5B-P1 real-time playback: a window, logic paced at 60 Hz from frame `from` (earlier frames fast-forward with
// interpolation paused), optional interpolation, present log and statistics written to the output directory.
struct ReplayPlay {
    uint64_t from=0,until=0;            // until 0: to the end of the tap
    std::optional<uint32_t> interp;     // unset: CORE_LIVE_INTERP
    bool vsync=false;
    uint32_t width=2560,height=720;
    std::set<uint64_t> dump;            // empty: the frames selected in the tap
    uint64_t racing_first=0,racing_last=0; // S5B-P3 race bit per frame; 0,0: racing from `from` (tap has no race word)
    bool prefetch=true;                 // B5: read and verify the tap on a helper thread (the game's render thread has no file reads)
};
// Replays the complete prefix, writing only the frames selected by the tap.
size_t replay_live(const std::filesystem::path& input,const std::filesystem::path& output,bool warp=true,const ReplayPlay* play=nullptr);
}
