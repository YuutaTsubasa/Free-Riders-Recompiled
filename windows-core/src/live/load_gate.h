// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "pso_phase.h"

namespace core::live {
inline bool loadhook_enabled(std::string_view value) {
    if(value=="on")return true;
    if(value=="off")return false;
    throw std::runtime_error("CORE_LIVE_LOADHOOK requires on or off");
}
inline bool loadhook_config() {
    const auto* value=std::getenv("CORE_LIVE_LOADHOOK");return loadhook_enabled(value?value:"on");
}
// B1 LOADGATE-TA: on = every solo race kind whose controller matches the race constructor's dispatch
// (sub_82246818) plus the guest-derived course phase fallback; off = LOADHOOK1's TA mode 4 / GP mode 1 /
// story mission mode 6 whitelist and archive-only phase lookup.
inline bool loadgate_solo_enabled(std::string_view value) {
    if(value=="on")return true;
    if(value=="off")return false;
    throw std::runtime_error("CORE_LIVE_LOADGATE_SOLO requires on or off");
}
inline bool loadgate_solo_config() {
    const auto* value=std::getenv("CORE_LIVE_LOADGATE_SOLO");return loadgate_solo_enabled(value?value:"on");
}
// Race constructor sub_82246818 (called only by the scene builder sub_82212C18) switches on race kind R+156:
//   0 -> R+160 (variant byte) == 0 ? sub_8224CDC0 (table 8219ECF0) : sub_82247868 + table 8219EB78
//   1 -> sub_823DCCB8 mission object + sub_82247868 + table 8219EB78 (story/mission)
//   2 -> sub_8224CAE8 (table 8219EC60), 3 -> sub_8226C170 (table 8219FAA0), 4 -> sub_8224C8C0 (table 8219EBE8)
// Every controller is built on sub_82247868 (mode at C+12 = the request's mode byte, state C+8, substate C+2146) and
// every derived update (sub_8224CA08, sub_8224CC30, sub_8224D340, sub_8226C3B8) first calls sub_82249328 on itself
// and treats 0 as "still loading". Kind 2 is the two-player menu entry (button 123 writes 2 to the player-count byte
// 0x82B0569F) and is excluded.
inline constexpr uint32_t loadgate_table(uint32_t kind,uint32_t variant) {
    switch(kind) {
    case 0:return variant?0x8219EB78u:0x8219ECF0u;
    case 1:return 0x8219EB78u;
    case 3:return 0x8219FAA0u;
    case 4:return 0x8219EBE8u;
    default:return 0;
    }
}
struct LoadGateGuest {
    uint32_t race{},controller{},course{};
    bool supported{},final_loading{},unexpected{};
    uint32_t kind{},variant{},table{},mode{}; // diagnostics and the B1 rules (appended: keeps aggregate order)
    bool legacy{}; // LOADHOOK1's whitelist also accepts it (CORE_LIVE_LOADGATE_SOLO=off keeps only these).
};
// Course phase implied by the race object itself (R+128 course, R+160 variant index into "tnd"), like F4b's request.
inline std::optional<uint32_t> loadgate_phase(const LoadGateGuest& guest) {
    if(guest.course<1 || guest.course>8 || guest.variant>0xFF)return {};
    return pso_calib_phase(2,uint8_t(guest.course),uint8_t(guest.variant));
}
// Read returns a checked big-endian scalar, or nullopt; widen before adding guest offsets.
template<class Read> LoadGateGuest loadgate_guest(Read read,uint32_t caller=0,bool final_check=true) {
    LoadGateGuest v;
    const auto word=[&](uint64_t address,unsigned width=4) {return read(address,width);};
    const auto pointer=[](std::optional<uint32_t> p) {return p && *p && !(*p&3);};
    const auto invalid=[&] {v.unexpected=true;v.supported=false;return v;};
    const auto race=word(0x83E52F8C);
    if(!pointer(race))return invalid();
    v.race=*race;
    const auto controller=word(uint64_t(v.race)+80),course=word(uint64_t(v.race)+128),kind=word(uint64_t(v.race)+156),
        variant=word(uint64_t(v.race)+160);
    if(!pointer(controller) || !course || !kind || !variant || (final_check && (!caller || caller!=*controller)))return invalid();
    v.controller=*controller;v.course=*course;v.kind=*kind;v.variant=*variant;
    const auto c=uint64_t(v.controller);
    const auto table=word(c),mode=word(c+12),players=word(c+140),solo=word(0x82B0569F,1);
    if(!table || !mode || !players || !solo)return invalid();
    v.table=*table;v.mode=*mode;
    const bool mission=*table==0x8219EB78 && *mode==6;
    v.legacy=((*table==0x8219EB78 && *mode==4) || mission || (*table==0x8219ECF0 && *mode==1)) && *kind==(mission?1u:0u);
    // Solo rule: the controller is the one the constructor installs for this kind. Mode-independent: the mode menu
    // (sub_8245C918) writes modes 1-4 for kind 0 and the story path uses 6 for kind 1.
    const bool dispatched=loadgate_table(*kind,*variant)==*table;
    if(!(v.legacy || dispatched) || *solo!=1 || *players!=0){v.legacy=false;return v;}
    if(v.course<1 || v.course>8)return invalid();
    v.supported=true;
    if(!final_check)return v;
    const auto state=word(c+8),substate=word(c+2146,1);
    if(!state || !substate)return invalid();
    if(*state!=1)return v;
    if(*substate>10)return invalid();
    if(*substate!=10)return v;
    const auto screen=word(0x83E53154),manager=word(0x83E52FDC);
    if(!pointer(screen) || !pointer(manager))return invalid();
    const auto screen_table=word(*screen),hidden=word(uint64_t(*screen)+108,1),pending=word(uint64_t(*manager)+72);
    if(!screen_table || *screen_table!=0x82198C18 || !hidden || !pending || *hidden>1)return invalid();
    v.final_loading=*hidden==0 && *pending==0;
    return v;
}
struct LoadGateSnapshot {
    uint64_t generation{},epoch{};
    PsoGateStatus status{};
    bool published{},enabled{};
};
enum class LoadGateResult {pass,hold,ready,timeout,failed,bypass,rephase};
struct PsoLoadGate {
    uint64_t generation{},epoch{},frames_held{},last_held_frame=UINT64_MAX;
    LoadGateGuest owner;
    LoadGateSnapshot snapshot;
    bool capable{},released{},started{};
    bool solo=true;  // CORE_LIVE_LOADGATE_SOLO
    bool rephased{}; // at most one guest-derived phase request per phase epoch
    uint32_t requested_phase{};
    double start_ms{},waited_ms{};
    void phase(uint64_t next) {
        epoch=next;snapshot={};released=started=rephased=false;frames_held=0;last_held_frame=UINT64_MAX;waited_ms=0;
    }
    void constructed(LoadGateGuest guest) {
        ++generation;owner=guest;capable=eligible(guest);requested_phase=0;phase(epoch);
    }
    bool eligible(const LoadGateGuest& guest) const {return guest.supported && (solo || guest.legacy);}
    // The caller switches to requested_phase (a new epoch, which clears release/start); the derived phase always
    // matches the guest course, so the following poll cannot ask again.
    bool request_phase(const LoadGateGuest& guest) {
        if(!solo || rephased)return false;
        const auto id=loadgate_phase(guest);
        if(!id)return false;
        rephased=true;requested_phase=*id;return true;
    }
    bool defers_fallback() const {return capable;}
    LoadGateResult poll(LoadGateGuest guest,uint32_t phase_id,double now_ms,uint64_t frame) {
        if(!capable)return LoadGateResult::pass;
        if(guest.unexpected || !eligible(guest) || guest.race!=owner.race || guest.controller!=owner.controller) {
            capable=false;released=false;return LoadGateResult::bypass;
        }
        if(!guest.final_loading)return LoadGateResult::pass;
        if(released) {
            if(guest.course==owner.course)return LoadGateResult::pass;
            rephased=false; // next course on the same controller: a new course, so a new request
            if(request_phase(guest))return LoadGateResult::rephase;
            capable=false;released=false;return LoadGateResult::bypass;
        }
        const bool course_matches=(phase_id>=2 && phase_id<18 && (phase_id-2)/2+1==guest.course) ||
            (phase_id>=18 && phase_id<26 && phase_id-17==guest.course);
        if(!course_matches) {
            // The archive owns the phase, but it opens after the constructor and may open late or not reopen for
            // this race: ask once for the course phase the race object implies; the next poll holds on that epoch.
            if(request_phase(guest))return LoadGateResult::rephase;
            capable=false;return LoadGateResult::bypass;
        }
        owner.course=guest.course;
        if(!started){started=true;start_ms=now_ms;}
        waited_ms=now_ms-start_ms;
        const bool current=snapshot.published && snapshot.generation==generation && snapshot.epoch==epoch;
        if(current && !snapshot.enabled){released=true;return LoadGateResult::bypass;}
        const auto result=pso_gate_result(current?snapshot.status:PsoGateStatus{1,1,0},waited_ms);
        if(result==PsoGateResult::waiting) {
            if(frame!=last_held_frame){++frames_held;last_held_frame=frame;}
            return LoadGateResult::hold;
        }
        released=true;
        return result==PsoGateResult::ready?LoadGateResult::ready:result==PsoGateResult::failed?LoadGateResult::failed:LoadGateResult::timeout;
    }
};
}
