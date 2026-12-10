// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// From knuckleslee's windows-core/src/live/interp_adapt.h (PR #467); only the namespace and include paths changed.
#include <algorithm>
#include <cstdint>

namespace sfr::pacing::interp {
// One logic frame as the render thread saw it. period_ms: time since the previous real frame's end_frame (<0: none);
// steps: logic updates in that time (above 1: a frame skip); gpu_ms: latest completed real image; racing: the frame
// is part of a running race (not menus, loading or pause).
struct AdaptSample {double period_ms=-1,gpu_ms=0;uint64_t steps=1;bool racing=false;};
// Blended images or real frames only. Blends cost a whole GPU image each, so they go first when the frames do not
// keep up: `slow` is a leaky count of slow frames, and reaching down_at (a few frames: blends must never slow the logic) drops
// them; a stall above stall_ms (a load) is ignored either way. They come back only after up_frames in a row in which
// frames keep up and n real images would fit well inside a logic frame. A return that is soon undone (relapse_frames)
// doubles the wait for the next one, up to 2^max_backoff, so a borderline scene settles instead of flickering.
struct Adapt {
    uint32_t images=2;
    double logic_ms=1000.0/60,slow_ratio=1.1,fit_ratio=0.75,stall_ms=100;
    uint32_t down_at=3,up_frames=180,slow_penalty=30,relapse_frames=600,max_backoff=5;
    bool real_only=false;
    uint32_t slow=0,fit=0,backoff=0,blended=600;double gpu=0;
    enum class Change:uint8_t {none,to_real,to_blend};
    double estimate_ms() const {return gpu*double(images);}
    uint32_t hold_frames() const {return up_frames<<backoff;}
    Change update(const AdaptSample& s) {
        if(!s.racing){slow=fit=0;return Change::none;}
        if(s.gpu_ms>0)gpu=gpu>0?gpu+(s.gpu_ms-gpu)/8:s.gpu_ms;
        if(s.period_ms<0 || (s.steps<=1 && s.period_ms>stall_ms))return Change::none;
        const bool late=s.steps>1 || s.period_ms>logic_ms*slow_ratio;
        if(!real_only) {
            if(blended<relapse_frames)++blended;
            slow=late?slow+1:slow?slow-1:0;
            if(slow<down_at)return Change::none;
            backoff=blended<relapse_frames?std::min(backoff+1,max_backoff):0;
            real_only=true;slow=fit=0;return Change::to_real;
        }
        if(!(gpu>0) || estimate_ms()>logic_ms*fit_ratio){fit=0;return Change::none;}
        if(late){fit=fit>slow_penalty?fit-slow_penalty:0;return Change::none;}
        if(++fit<hold_frames())return Change::none;
        real_only=false;slow=fit=blended=0;return Change::to_blend;
    }
};
}
