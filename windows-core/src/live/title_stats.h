// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
namespace core::live {
struct TitleNotice {
    std::wstring normal,notice;
    double until=0;
    void show(std::wstring text,double now) {notice=std::move(text);until=now+1;}
    bool active(double now) const {return !notice.empty() && now<until;}
    const std::wstring& text(double now) const {return active(now)?notice:normal;}
};
// Window-title statistics. Single-threaded by contract: the window's owning (render) thread both feeds and reads it,
// so the hot path only does a few arithmetic operations and a vector push; window APIs are only touched by the timer.
struct TitleStatsSnapshot {
    uint64_t frames{};
    double fps{},avg_ms{},max_ms{},gpu_p50_ms{};
};
class TitleStats {
    std::vector<double> gpu_;
    double frame_sum_{},frame_max_{};
    uint64_t frames_{};
public:
    void frame(double ms) {++frames_;frame_sum_+=ms;frame_max_=std::max(frame_max_,ms);}
    void gpu(double ms) {if(gpu_.size()<4096)gpu_.push_back(ms);}
    // Summarizes and resets the window; `window_s` is the elapsed wall time since the previous take().
    TitleStatsSnapshot take(double window_s) {
        TitleStatsSnapshot s;s.frames=frames_;
        if(frames_ && window_s>0){s.fps=double(frames_)/window_s;s.avg_ms=frame_sum_/double(frames_);s.max_ms=frame_max_;}
        if(!gpu_.empty()){const auto mid=gpu_.begin()+(gpu_.size()-1)/2;std::nth_element(gpu_.begin(),mid,gpu_.end());s.gpu_p50_ms=*mid;}
        gpu_.clear();frame_sum_=frame_max_=0;frames_=0;return s;
    }
};
// "<base> | <fps> FPS | <avg> ms (max <max>) | GPU <p50> ms | <W>×<H>[ | PSO <pending>]"
inline std::wstring format_title_stats(const std::wstring& base,const TitleStatsSnapshot& s,uint32_t width,uint32_t height,uint64_t pso_pending) {
    wchar_t text[256];
    std::swprintf(text,256,L" | %.0f FPS | %.1f ms (max %.1f) | GPU %.1f ms | %u×%u",s.fps,s.avg_ms,s.max_ms,s.gpu_p50_ms,width,height);
    return base+text+(pso_pending?L" | PSO "+std::to_wstring(pso_pending):L"");
}
}
