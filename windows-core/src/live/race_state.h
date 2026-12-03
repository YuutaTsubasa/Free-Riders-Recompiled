// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <optional>

namespace core::live {
// The race proper: race R=[0x83E52F8C] whose controller C=[R+80] is in state C+8 = 10 (countdown) or 11 (running)
// and not paused (C+2088 pause owner, its byte +123), the fields race_progress.h and load_gate.h already use. Its
// word is also set while a course loads and on the results, which are state 1 and states above 11. A controller
// whose states mean something else, or any unreadable field, is simply not running. Pure: Read(address,width) returns
// a checked big-endian scalar or nullopt. paused=true selects the paused race instead (photo mode/probe).
template<class Read> bool race_running(Read read,bool paused=false) {
    const auto pointer=[](std::optional<uint32_t> p) {return p && *p && !(*p&3);};
    const auto race=read(0x83E52F8Cull,4u);if(!pointer(race))return false;
    const auto controller=read(uint64_t(*race)+80,4u);if(!pointer(controller))return false;
    const auto state=read(uint64_t(*controller)+8,4u);if(!state || (*state!=10 && *state!=11))return false;
    const auto pause=read(uint64_t(*controller)+2088,4u);if(!pause)return false;
    if(!*pause)return !paused;
    const auto held=read(uint64_t(*pause)+123,1u);return held && (paused?*held!=0:*held==0);
}
// The results ring is up: the ring object (controller +2088) outside the race proper (phases 10 and 11 are the pause,
// which race_running reads with its held byte). The scene behind it holds still, and a blend across it ghosts the ring.
template<class Read> bool race_menu(Read read) {
    const auto pointer=[](std::optional<uint32_t> p) {return p && *p && !(*p&3);};
    const auto race=read(0x83E52F8Cull,4u);if(!pointer(race))return false;
    const auto controller=read(uint64_t(*race)+80,4u);if(!pointer(controller))return false;
    const auto state=read(uint64_t(*controller)+8,4u);if(!state || *state==10 || *state==11)return false;
    return pointer(read(uint64_t(*controller)+2088,4u));
}
}
