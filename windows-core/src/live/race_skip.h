// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string_view>

namespace core::live {
// CORE_RACE_FRAMESKIP / settings.ini race_frameskip: "on" (default) | "off".
inline bool race_frameskip_enabled(std::string_view value) {
    if(value=="on")return true;
    if(value=="off")return false;
    throw std::runtime_error("CORE_RACE_FRAMESKIP requires on or off");
}
// Race catch-up by undrawn updates. Every game update keeps its fixed 1/(60*k) s step. A race keeps a
// schedule of one step per update. Ending an update more than one step behind it makes the next update undrawn: the
// guest runs it whole, the recorder hands the renderer no draws, and being short it lets the race catch up.
//   on time     the update waits for its slot (wait_ms), which also replaces the 60 Hz cap: the cap would hold undrawn
//               updates to a sixtieth of a second, and a late update would forget how late it was.
//   up to a step late: drawn, no wait; the next updates win the time back.
//   long stall  more than forgive_steps behind (a hitch, or a machine too slow even undrawn): the time is given up and
//               the schedule restarts from now, so nothing bursts, and the race slows as on the console.
// At most max_skips undrawn in a row. Undrawn updates that themselves take a step or more cannot catch up, so they only
// cost the screen its frames: then only one every probe_frames tests whether that changed. The first warmup_frames of a
// race are always drawn (one-time render-to-texture passes at its start). Pure: time comes in, a decision goes out.
struct RaceCatchupConfig {double step_ms=1000.0/60,forgive_steps=6;uint32_t max_skips=3,warmup_frames=30,probe_frames=60;};
class RaceCatchup {
public:
    using Config=RaceCatchupConfig;
    // skip: do not draw the next update. wait_ms: pause before it (0: none); below 0: not racing, the ordinary 60 Hz cap.
    struct Decision {bool skip=false;double wait_ms=-1;};
    explicit RaceCatchup(Config config={}):config_(config),base_config_(config) {}
    void rate(unsigned rate) {
        if(rate==rate_)return;
        if(!rate)throw std::runtime_error("zero logic rate");
        // A third-step round trip loses a binary64 ULP; retain the original x1/x2 arithmetic.
        if(rate_>2 || rate>2){config_=base_config_;rate_=1;}
        config_.step_ms*=double(rate_)/rate;
        config_.forgive_steps*=double(rate)/rate_;
        config_.max_skips=config_.max_skips/rate_*rate;
        config_.warmup_frames=config_.warmup_frames/rate_*rate;
        config_.probe_frames=config_.probe_frames/rate_*rate;
        rate_=rate;reset();
    }
    Decision next(double now,bool running) {
        if(!running){reset();return {};}
        const double step=config_.step_ms;
        if(!started_){started_=true;start_=last_=now;due_=now+step;return {};}
        if(run_) { // The update that just ended was undrawn. A hitch counts as two steps at most.
            const double took=std::min(now-last_,2*step);undrawn_ms_=undrawn_ms_>0?undrawn_ms_+(took-undrawn_ms_)/8:took;
        }
        last_=now;++frames_;
        const double late=now-due_;late_ms_=std::max(late,0.0);due_+=step;
        if(late<0){run_=0;return {false,-late};}
        if(late>config_.forgive_steps*step){due_=now+step;run_=0;++resyncs_;return {false,0};}
        const bool behind=late>step && run_<config_.max_skips && frames_>config_.warmup_frames;
        if(behind && (undrawn_ms_<step || !(frames_%config_.probe_frames))){++run_;++skips_;++total_;return {true,0};}
        if(behind)++blocked_;
        run_=0;return {false,0};
    }
    uint64_t total_skips() const {return total_;}     // over all races
    uint64_t race_frames() const {return frames_;}    // this race, like the rest
    uint64_t race_skips() const {return skips_;}
    uint64_t resyncs() const {return resyncs_;}       // stalls given up
    uint64_t blocked() const {return blocked_;}       // skips held back because undrawn updates are too slow
    double undrawn_ms() const {return undrawn_ms_;}   // average undrawn update
    double late_ms() const {return late_ms_;}         // how far behind the last update ended
    double speed() const {return last_>start_?double(frames_)*config_.step_ms/(last_-start_):1;} // game time / real time
private:
    void reset() {started_=false;run_=0;frames_=skips_=resyncs_=blocked_=0;undrawn_ms_=late_ms_=0;start_=last_=due_=0;}
    Config config_;
    Config base_config_;
    unsigned rate_=1;
    bool started_=false;
    uint32_t run_=0;
    uint64_t frames_=0,skips_=0,total_=0,resyncs_=0,blocked_=0;
    double start_=0,last_=0,due_=0,undrawn_ms_=0,late_ms_=0;
};
}
