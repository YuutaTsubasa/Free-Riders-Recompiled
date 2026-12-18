// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
// Ported from Free-Riders-Recompiled fcf9b77 nui_hooks.cpp, nui_race_hooks.cpp,
// nui_speech.cpp and diagnostic_main.cpp (GPL-3.0). Opt-in scripted/live input.
#include "runtime.h"
#include "local_profile.h"
#include "input_runtime.h"
#include "input_script.h"
#include "nui_input.h"
#include "logic_rate.h"
#include "guest_services.h"
#include "race_observer.h"
#include "achievement_hooks.h"
#include "live/photo_mode.h"
#include "live/menu_pointer.h"
#include "nui_kinect.h"
#include "photo_ring.h"
#include "guest_device.h"
#include <Windows.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <thread>
#ifdef CORE_IMPORT_METRICS
#include <unordered_map>
#endif

#define ORIGINAL(name) PPC_FUNC(core_original_##name)
ORIGINAL(sub_824B1588); ORIGINAL(sub_8276FD88); ORIGINAL(sub_8276DF30);
ORIGINAL(sub_82770668); ORIGINAL(sub_8276FEE0); ORIGINAL(sub_827707B0);
ORIGINAL(sub_82764620); ORIGINAL(sub_82494658); ORIGINAL(sub_82438930);
ORIGINAL(sub_82246818); ORIGINAL(sub_8224C8B0);
ORIGINAL(sub_82249328);
ORIGINAL(sub_8224E2E0);
ORIGINAL(sub_822724B0);
ORIGINAL(sub_823EF348);
ORIGINAL(sub_82437F38); ORIGINAL(sub_82439530);
ORIGINAL(sub_822B72E0); ORIGINAL(sub_822C9A80); ORIGINAL(sub_822CAF48);
ORIGINAL(sub_822C6200); ORIGINAL(sub_82918418);
ORIGINAL(sub_8246A6D0); ORIGINAL(sub_824578F0); ORIGINAL(sub_82456700);
ORIGINAL(sub_82463808); ORIGINAL(sub_82764728); ORIGINAL(sub_822CB9B8);
ORIGINAL(sub_823FAEC0); ORIGINAL(sub_82408998); ORIGINAL(sub_823DC2D0); ORIGINAL(sub_822C8D88);
#define UNSCRIPTED(name) if (!core::input_script()) { core_original_##name(ctx,base); return; }

// Pause vtable 8219FB3C: hide its ring/label draw, leave the normal 82272430 update alive.
PPC_FUNC(sub_822724B0) {
    if(!core::live::photo::mode.active.load(std::memory_order_relaxed))core_original_sub_822724B0(ctx,base);
}

namespace {
std::atomic<uint64_t> input_tick{0};
unsigned input_step_ticks=1000, input_remainder=0, input_rate=1;
std::atomic<uint32_t> enrollment{0xFFFFFFFFu}, second_enrollment{0xFFFFFFFFu}, sensor_frame{0};
const auto sensor_started=std::chrono::steady_clock::now();
std::atomic<bool> menu_ready{false}, race_begin{false};
std::mutex sensor_mutex;
std::jthread sensor_events;
std::atomic<bool> sensor_failed{false};
std::string pending_word;
core::RaceInput race_input, second_input;
core::TwoPlayerRace two_players;
uint16_t previous_buttons=0;
uint16_t pressed=0, second_pressed=0;
core::MenuPad menu_pad, second_menu_pad;
core::MenuProgress menu_progress, second_menu_progress;
uint32_t menu_manager=0, servicing_manager=0;
bool menu_serviced=false, second_serviced=false;
uint64_t menu_manager_update=0;
std::atomic<uint64_t> ring_update{0};
bool live_input() { return core::input_script() && core::input_script()->live(); }
bool racing_now() { return core::load(0x83E52F8C,4)!=0; }
// NK1 feature switches: on unless set to 0.
bool switch_on(const char* name) { const char* value=std::getenv(name); return !value || std::string_view(value)!="0"; }
core::HudToggle hud_toggle;
core::RelaySwap relay_swap;
bool relay_enabled() { static const bool on=switch_on("CORE_RELAY_SWAP"); return on; }
// The second pad is around: one load and a branch, and nothing else, for a lone first player.
bool second_around() {
    static const bool on=switch_on("CORE_SECOND_PAD");
    return on && (core::input_script()->second_present() || two_players.active());
}
bool hud_enabled() { static const bool on=switch_on("CORE_HUD_TOGGLE"); return on && core::input_script(); }
// The pause object: race controller +2088 (82272020).
bool race_paused(uint32_t race) {
    auto& memory=*guest_thread->memory;
    if (!race || !memory.is_committed(race+80,4)) return false;
    const uint32_t controller=uint32_t(core::load(race+80,4));
    return controller && memory.is_committed(controller+2088,4) && core::load(controller+2088,4)!=0;
}
core::live::LoadGateGuest loadgate_guest(uint32_t controller=0,bool final_check=true) {
    core::live::LoadGateGuest value;
    try {
        value=core::live::loadgate_guest([](uint64_t address,unsigned width)->std::optional<uint32_t> {
            if(!address || address+width>GuestMemory::size || (width==4 && (address&3)) ||
                !guest_thread->memory->is_committed(uint32_t(address),width))return {};
            return uint32_t(core::load(uint32_t(address),width));
        },controller,final_check);
    }catch(const std::exception&){value.unexpected=true;}
    if(value.unexpected) {
        static std::atomic<bool> reported{false};
        if(!reported.exchange(true))core::diagnostic_log("PSO_LOADGATE unexpected_guest_state action=fail_open\n");
    }
    return value;
}
std::atomic<uint64_t> input_updates{0}, dialog_update{0}, menu_page_update{0};
uint32_t dialog_layout=0, last_dialog=0, last_layout=~0u;
std::atomic<bool> dialog_seen{false};
std::atomic<uint32_t> menu_page_now{0}; // (live input)
std::atomic<uint64_t> pointer_snap{0};
std::atomic<uint32_t> cursor_manager{0}; // the manager whose cursor update ran last (82455EB8 r3): menus or the race's pause // bit 63: the mouse points now; x, y in 1/16 px as menu_pointer::packed // the first player's active menu page at menu_page_update (live input)
uint32_t active_box=0, original_body=0;
constexpr uint32_t words=0x71720000, body=0x71730000;
thread_local uint32_t live_race_source=0;
// At a relay gate the game clears the binding every update (822E3198) and binds the next racer again, so the body swap
// cannot take until that racer leaves, and leaving needs the pad's detector answers (Side, read by 822E6380).
bool pad_racing() { return core::input_script() && active_box && (core::load(active_box+120,4)==body || (core::load(0x83E515E7,1)==3 && core::load(0x83E52F8C,4))); }
void checked(uint32_t address,uint32_t size) {
    if (!address || !guest_thread->memory->is_committed(address,size)) throw std::runtime_error("invalid NUI guest buffer");
}
uint32_t guest_call(PPCContext& ctx,uint8_t* base,PPCFunc* function,uint32_t a,uint32_t b=0,uint32_t c=0,uint32_t d=0) {
    const PPCContext saved=ctx;
    ctx.r3.u64=a; ctx.r4.u64=b; ctx.r5.u64=c; ctx.r6.u64=d;
    uint32_t result;
    try { function(ctx,base); result=ctx.r3.u32; }
    catch (...) { ctx=saved; throw; }
    ctx=saved; return result;
}
// In a two-player race the first player's objects answer with the manager's record (ours), the second's with their own
// (upstream docs/race-controls.md:97-147, nui_race_hooks.cpp:254-265). Loading can replace them, so ask each time.
bool second_record(uint32_t record) { return record && record!=body && record!=original_body; }
// Upstream nui_race_hooks.cpp:155-188: the source holds the player's object, whose vtable[1] returns the record.
uint32_t record_of_source(PPCContext& ctx,uint8_t* base,uint32_t source) {
    auto& memory=*guest_thread->memory;
    if (!source || !memory.is_committed(source,4)) return 0;
    const uint32_t object=uint32_t(core::load(source,4));
    if (!object || !memory.is_committed(object,8)) return 0;
    const uint32_t vtable=uint32_t(core::load(object,4));
    if (!vtable || !memory.is_committed(vtable+4,4)) return 0;
    const uint32_t method=uint32_t(core::load(vtable+4,4));
    if (!method) return 0;
    if (method==0x82918418) return uint32_t(core::load(object+4,4)); // lwz r3,4(r3); blr
    const PPCContext saved=ctx;
    ctx.r3.u64=object;
    try { core::call_indirect(ctx,base,method); }
    catch (...) { ctx=saved; throw; }
    const uint32_t record=ctx.r3.u32;
    ctx=saved; return record;
}
bool second_source(PPCContext& ctx,uint8_t* base,uint32_t source) { return two_players.active() && second_record(record_of_source(ctx,base,source)); }
// Which skeleton slot the first player is: the binding (82222B80) picks by position, not by slot. +120 is the first
// player, its +768 the skeleton data, +4 the tracking id (upstream nui_player_routing.h:8-11).
bool second_reversed() {
    static bool reversed=false;
    auto& memory=*guest_thread->memory;
    const uint32_t box=uint32_t(core::load(0x83E52F88,4));
    if (!box || !memory.is_committed(box+120,4)) return reversed;
    const uint32_t record=uint32_t(core::load(box+120,4));
    if (!record || !memory.is_committed(record+768,4)) return reversed;
    const uint32_t data=uint32_t(core::load(record+768,4));
    if (!data || !memory.is_committed(data,8) || core::load(data,4)!=2) return reversed;
    const auto id=core::load(data+4,4);
    if ((id==1 && reversed) || (id==2 && !reversed)) {
        reversed=id==2;
        core::diagnostic_log("NUI_PLAYER_ROUTING first_tracking_id=%u\n",unsigned(id));
    }
    return reversed;
}
template<class Visit> void page_buttons(uint32_t page,Visit visit) {
    checked(page,348);
    const uint32_t first=uint32_t(core::load(page+300,4)), limit=uint32_t(core::load(page+304,4));
    if (limit<first || (limit-first)%8) throw std::runtime_error("invalid menu button list");
    const uint32_t end=first+std::min(limit-first,128u*8);
    if (end!=first) checked(first,end-first);
    for (uint32_t at=first;at<end;at+=8) {
        const uint32_t button=uint32_t(core::load(at,4));
        if (button) { checked(button,496); if (!visit(button)) return; }
    }
}
template<class Visit> void menu_buttons(uint32_t manager,Visit visit) {
    checked(manager,504);
    const uint32_t first=uint32_t(core::load(manager+80,4)), limit=uint32_t(core::load(manager+84,4));
    if (limit<first || (limit-first)%8) throw std::runtime_error("invalid menu page list");
    const uint32_t end=first+std::min(limit-first,64u*8);
    if (end!=first) checked(first,end-first);
    bool keep=true;
    for (uint32_t at=first;at<end && keep;at+=8)
        if (const auto page=uint32_t(core::load(at,4))) page_buttons(page,[&](uint32_t button) { return keep=visit(button); });
}
#ifdef CORE_IMPORT_METRICS
std::atomic<uint64_t> board_calls{0}, board_forward{0};
void observe_preparation(uint32_t race) {
    static thread_local std::unordered_map<uint32_t,uint32_t> previous;
    checked(race,2412);
    const auto state=uint32_t(core::load(race+2408,4));
    const auto [it,inserted]=previous.try_emplace(race,state);
    if (inserted || it->second!=state) {
        it->second=state;
        core::diagnostic_log("RACE_PREPARATION race=0x%08X state=%u\n",race,state);
    }
}
#endif
void accelerate(PPCContext& ctx,uint8_t* base) {
    const uint32_t results=ctx.r5.u32;
    checked(results,12);
    const uint64_t entry=core::load(results,4)+core::load(results+8,4)*84;
    if (entry>UINT32_MAX-8) throw std::runtime_error("invalid NUI detector entry");
    checked(uint32_t(entry),8);
    const auto pad=core::input_script()->poll(second_source(ctx,base,ctx.r4.u32) ? 1 : 0).state;
    // Upstream's normalized left_y >= .65, with the same 7849 dead zone.
    const bool forward=pad.connected && pad.ly>=24046;
#ifdef CORE_IMPORT_METRICS
    ++board_calls;
    if (forward) ++board_forward;
#endif
    if (forward) core::store(uint32_t(entry)+4,core::load(uint32_t(entry)+4,4)|0x8000,4);
    ctx.r3.u64=forward ? 1 : 0;
}
void sample_input(uint32_t clock) {
    if (!core::input_script() || clock!=0x83E53810) return;
    const unsigned rate=core::logic_rate();
    const float seconds=rate==1 ? 1.0f/60.0f : (1.0f/60.0f)*(1.0f/float(rate));
    if (core::load(clock,4)!=0x821AAA50 || core::load(clock+40,4)!=std::bit_cast<uint32_t>(1.0f/float(rate)) ||
        core::load(clock+36,4)!=std::bit_cast<uint32_t>(seconds)) throw std::runtime_error("script requires the verified simulation step");
    if (sensor_failed.load()) throw std::runtime_error("NUI event signal failed");
    if (rate!=input_rate) { input_rate=rate; input_remainder=0; }
    input_step_ticks=(1000+input_remainder)/rate;
    input_remainder=(1000+input_remainder)%rate;
    const uint64_t tick=input_tick.load();
    if (tick>UINT64_MAX-input_step_ticks) throw std::runtime_error("input tick overflow");
    auto& script=*core::input_script();
    if (menu_ready.load() && script.anchor(core::InputAnchor::menu_ready,tick))
        core::diagnostic_log("INPUT_ANCHOR name=menu_ready tick=%llu\n",tick);
    if (race_begin.load() && script.anchor(core::InputAnchor::race_begin,tick))
        core::diagnostic_log("INPUT_ANCHOR name=race_begin tick=%llu\n",tick);
    if (!pending_word.empty()) throw std::runtime_error("speech was not consumed by an input update");
    pending_word=script.sample(tick);
    const auto pad=script.poll(0).state;
    race_input.update(pad,seconds,rate);
    if (second_around()) {
        const bool was=two_players.active();
        two_players.update(script.second_present(),racing_now(),core::load(0x83E515E7,1)==3);
        if (was!=two_players.active()) core::diagnostic_log("NUI_TWO_PLAYER_RACE active=%u\n",unsigned(!was));
        second_input.update(script.poll(1).state,seconds,rate);
    } else two_players.idle();
    input_tick.store(tick+input_step_ticks);
}
}
void core::input_menu_ready() { if (input_script()) menu_ready.store(true); }
void core::input_race_begin() { if (input_script()) race_begin.store(true); }
void core::input_menu_page() { if (input_script()) menu_page_update.store(input_updates.load()); }
void core::stop_nui_input() { std::lock_guard lock(sensor_mutex); sensor_events={}; }
#ifdef CORE_IMPORT_METRICS
void core::observe_race_input() {
    const auto pad=input_script() ? input_script()->poll(0).state : PadState{};
    core::diagnostic_log("PLAYER_INPUT pad_body=%u connected=%u ly=%d board_calls=%llu board_forward=%llu\n",
        unsigned(pad_racing()),unsigned(pad.connected),int(pad.ly),board_calls.load(),board_forward.load());
}
#endif

// Upstream fcf9b77 nui_race_hooks.cpp:1104-1124: r3 is the rider's race
// actor, not [83E52F8C]. Keep original start/wait/end actions intact.
PPC_FUNC(sub_822B72E0) {
    const uint32_t race=ctx.r3.u32;
#ifdef CORE_IMPORT_METRICS
    observe_preparation(race);
#endif
    core_original_sub_822B72E0(ctx,base);
#ifdef CORE_IMPORT_METRICS
    observe_preparation(race);
#endif
    if (!pad_racing()) return;
    checked(race,2412);
    const auto state=uint32_t(core::load(race+2408,4));
    if (state>=2 && state<=6) {
        core::store(race+2408,7,4);
        core::diagnostic_log("NUI_RACE_PREPARATION skipped=%u\n",state);
#ifdef CORE_IMPORT_METRICS
        observe_preparation(race);
#endif
    }
}

// Upstream nui_race_hooks.cpp:603-635: the live consumer's accessor returns
// its own record; changing only the manager's record misses that reader.
PPC_FUNC(sub_822C6200) {
    const uint32_t previous=live_race_source;
    live_race_source=pad_racing() ? ctx.r3.u32 : 0;
    try { core_original_sub_822C6200(ctx,base); }
    catch (...) { live_race_source=previous; throw; }
    live_race_source=previous;
}
PPC_FUNC(sub_82918418) {
    const uint32_t object=ctx.r3.u32;
    core_original_sub_82918418(ctx,base);
    const uint32_t record=ctx.r3.u32;
    if (!pad_racing() || !live_race_source || !record) return;
    checked(live_race_source,4);
    if (core::load(live_race_source,4)!=object) return;
    checked(record,core::race_body_size);
    std::array<uint8_t,core::race_body_size> bytes{};
    guest_thread->memory->read(record,bytes.data(),bytes.size());
    (two_players.active() && second_record(record) ? second_input : race_input).write(bytes);
    guest_thread->memory->write(record,bytes.data(),bytes.size());
}
// The gesture group's update: detectors, filter, masks, then the published result (this+28). Reach goes on the published result,
// so it holds on any road and steering stays; the riding pose plays it. Behaviour measured from the No Kinect Patch, no code of it.
ORIGINAL(sub_822A8AB0);
PPC_FUNC(sub_822A8AB0) {
    const uint32_t group=ctx.r3.u32;
    core_original_sub_822A8AB0(ctx,base);
    if (!pad_racing()) return;
    checked(group+16,16); checked(group+404,4);
    const uint32_t source=uint32_t(core::load(group+404,4));
    const uint32_t flags=(second_source(ctx,base,source) ? second_input : race_input).reach_flags();
    if (!flags) return;
    const uint64_t entry=core::load(group+16,4)+core::load(group+28,4)*84;
    if (entry>GuestMemory::size-84) throw std::runtime_error("invalid race gesture result");
    checked(uint32_t(entry),84);
    core::store(uint32_t(entry)+4,core::load(uint32_t(entry)+4,4)|flags,4);
}
// Upstream nui_race_hooks.cpp:852-859: pad forward drives both board detectors.
PPC_FUNC(sub_822C9A80) {
    if (!pad_racing()) { core_original_sub_822C9A80(ctx,base); return; }
    accelerate(ctx,base);
}
PPC_FUNC(sub_822CAF48) {
    if (!pad_racing()) { core_original_sub_822CAF48(ctx,base); return; }
    accelerate(ctx,base);
}

// The story scene's skip (its only caller is 823DB7E8, in the scene's own update; a race never runs it): both hands up
// fill +944 by the frame step (the clock's +40, 1.0 at 60 Hz) up to 45.0 (821A8ED8) and answer 2, and +944 draws the gauge
// (823E2D8C). Holding X or Start fills the same gauge. The hand on SKIP (START, NUI_SCENE_SKIP_CURSOR) still works.
PPC_FUNC(sub_823DC2D0) {
    static const bool on=switch_on("CORE_SCENE_HOLD_SKIP");
    if (!on || !core::input_script()) { core_original_sub_823DC2D0(ctx,base); return; }
    const uint32_t scene=ctx.r3.u32;
    checked(scene,948);
    const float before=std::bit_cast<float>(uint32_t(core::load(scene+944,4)));
    core_original_sub_823DC2D0(ctx,base);
    if (ctx.r3.u32==2) return;
    static core::SceneSkipHold hold;
    if (!hold.update(core::input_script()->poll(0).state,racing_now(),input_updates.load())) return;
    const float step=std::bit_cast<float>(uint32_t(core::load(uint32_t(core::load(uint32_t(core::load(0x83E516A0,4))+24,4))+40,4)));
    const float gauge=std::min(before+step,45.0f);
    core::store(scene+944,std::bit_cast<uint32_t>(gauge),4);
    const uint32_t answer=gauge<45.0f ? 1 : 2;
    core::store(scene+940,answer,4);
    ctx.r3.u64=answer;
    if (answer==2) core::diagnostic_log("NUI_SCENE_HOLD_SKIP frame=%llu\n",input_updates.load());
}

// The HUD's update: state 2 (+68) starts it, state 3 runs; r3+4 is the root its own 82408998 calls use (823FB03C).
PPC_FUNC(sub_823FAEC0) {
    if (!hud_enabled()) { core_original_sub_823FAEC0(ctx,base); return; }
    const uint32_t hud=ctx.r3.u32;
    checked(hud,128);
    const auto state=uint32_t(core::load(hud+68,4));
    if (state==2) hud_toggle.restart();
    core_original_sub_823FAEC0(ctx,base);
    if (state!=3) return;
    const int mode=hud_toggle.sync();
    if (mode<0) return;
    guest_call(ctx,base,core_original_sub_82408998,uint32_t(core::load(hud+4,4)),uint32_t(mode),0);
    core::diagnostic_log("NUI_HUD_APPLY mode=%d\n",mode);
}
PPC_FUNC(sub_82408998) {
    if (hud_enabled() && ctx.r3.u32==uint32_t(core::load(0x83E52FA0,4)) && hud_toggle.game_call(ctx.r4.u32)) return;
    core_original_sub_82408998(ctx,base);
}

// Upstream fcf9b77 game_patches.cpp:35-52 (GPL-3.0): a failed image stream
// leaves stale texture pointers for the destructor. Apply even without a script.
PPC_FUNC(sub_82437F38) {
    const uint32_t object=ctx.r3.u32;
    checked(object,84);
    core::zero(object+12,16);
    core_original_sub_82437F38(ctx,base);
    core::diagnostic_log("GAME_PATCH camera_image_slots object=0x%08X initialized=%u\n",
                 object,unsigned(core::load(object+77,1)));
}
// Upstream fcf9b77 nui_hooks.cpp:1950-1960 (GPL-3.0): the worker may run
// before the main thread has created the manager's DepthView resource.
PPC_FUNC(sub_82439530) {
    const uint32_t manager=ctx.r3.u32;
    checked(manager,7740);
    if (!core::load(manager+7736,4)) {
        static std::atomic<uint32_t> skipped{0};
        if (skipped.fetch_add(1,std::memory_order_relaxed)<4)
            core::diagnostic_log("NUI_DEPTH_VIEW_SKIPPED manager=0x%08X\n",manager);
        return;
    }
    core_original_sub_82439530(ctx,base);
}

PPC_FUNC(sub_824B1588) {
    const uint32_t clock=ctx.r3.u32;
    core_original_sub_824B1588(ctx,base);
    core::logic_rate_clock(clock);
    sample_input(clock);
}
PPC_FUNC(sub_82246818) {
    const uint32_t object=ctx.r3.u32;
    core_original_sub_82246818(ctx,base);
    core::race_constructed(object);
    if(guest_thread->device && guest_thread->device->pso_loadgate_enabled()) {
        auto guest=loadgate_guest(0,false);
        if(guest.race!=object){guest.supported=false;guest.unexpected=true;}
        guest_thread->device->pso_loadgate_constructed(guest);
    }
}
PPC_FUNC(sub_82249328) {
    if(guest_thread && guest_thread->device && guest_thread->device->pso_loadgate_enabled() &&
        guest_thread->device->pso_loadgate(loadgate_guest(ctx.r3.u32))) {
        ctx.r3.u64=0;return;
    }
    core_original_sub_82249328(ctx,base);
}
PPC_FUNC(sub_8224C8B0) {
    const uint32_t controller=ctx.r3.u32;
    core_original_sub_8224C8B0(ctx,base);
    core::race_updated(controller);
}
PPC_FUNC(sub_8224E2E0) {
    const uint32_t controller=ctx.r3.u32;
    core_original_sub_8224E2E0(ctx,base);
    core::race_updated(controller);
}
PPC_FUNC(sub_8276FD88) {
    UNSCRIPTED(sub_8276FD88);
    core::diagnostic_log("NUI_INITIALIZE backend=scripted-skeleton images=original-failure\n");
    ctx.r3.u64=0;
}
PPC_FUNC(sub_8276DF30) {
    UNSCRIPTED(sub_8276DF30);
    core::stop_nui_input(); ctx.r3.u64=0;
}
PPC_FUNC(sub_82770668) {
    UNSCRIPTED(sub_82770668);
    if (ctx.r3.u32) {
        auto event=core::retain_native_event(ctx.r3.u32);
        if (!event) throw std::runtime_error("NUI skeleton event is not an event");
        std::lock_guard lock(sensor_mutex);
        sensor_events={};
        sensor_events=std::jthread([event](std::stop_token stop) {
            while (!stop.stop_requested()) {
                std::this_thread::sleep_for(std::chrono::microseconds(33333));
                if (!stop.stop_requested() && !SetEvent(event.get())) { sensor_failed.store(true); return; }
            }
        });
    }
    ctx.r3.u64=0;
}
PPC_FUNC(sub_8276FEE0) {
    UNSCRIPTED(sub_8276FEE0);
    core::stop_nui_input(); ctx.r3.u64=0;
}
PPC_FUNC(sub_827707B0) {
    UNSCRIPTED(sub_827707B0);
    const uint32_t frame=ctx.r4.u32;
    if (!frame) { ctx.r3.u64=0x80004003u; return; }
    checked(frame,core::skeleton_size);
    const auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-sensor_started).count();
    const auto pad=core::input_script()->poll(0).state;
    // A real Kinect and the first pad take turns (nui_kinect.h): the pad, keyboard or mouse plays from its first touch
    // until it has been left alone for two seconds, the sensor's player otherwise; nobody in view is the pad's.
    const bool racing=core::load(0x83E52F8C,4)!=0;
    const uint64_t update=input_updates.load();
    const bool menu_recent=update-menu_page_update.load()<=30 ||
        (live_input() && ring_update.load() && update-ring_update.load()<=30);
    const bool dialog_recent=dialog_seen.load() && update-dialog_update.load()<=30;
    if (core::kinect::wanted()) {
        static int64_t manual_ms=-1000000;
        static uint32_t last_pointer=0;
        const auto pointer=core::live::menu_pointer::read().serial;
        const bool touched=(pad.connected && (pad.buttons || pad.lt>30 || pad.rt>30 || std::abs(pad.lx)>8000 ||
            std::abs(pad.ly)>8000 || core::right_stick_moved(pad))) || pointer!=last_pointer || core::live::menu_pointer::held.load();
        last_pointer=pointer;
        if (touched) manual_ms=elapsed;
        // Upstream pause_gesture_active: a race with no menu page, menu, ring or dialog up in the last half second.
        const bool pause_allowed=racing && !menu_recent && !dialog_recent && !(menu_manager && update-menu_manager_update<=30);
        if (core::kinect::write_skeleton(frame,elapsed-manual_ms<2000,pause_allowed)) { pointer_snap.store(0,std::memory_order_relaxed); ctx.r3.u64=0; return; }
    }
    // Upstream nui_hooks.cpp:905-919 / nui_skeleton.cpp:123: START centres
    // the raised menu hand only when no page, dialog, race or camera owns it.
    static bool start_held=false, scene_cursor=false;
    // The left mouse button is START here (menu_pointer.h held): the SKIP is pressed, never hovered.
    const bool start=(pad.connected && (pad.buttons&0x10)) || (live_input() && core::live::menu_pointer::held.load());
    // Unlike upstream's latch, the pad hand leaves SKIP on release so charging still requires a hold.
    if (!start || racing || menu_recent || dialog_recent || (pad.buttons&0x2000)) scene_cursor=false;
    if (start && !start_held && !racing && !menu_recent && !dialog_recent && !(pad.buttons&0x2000)) {
        scene_cursor=true;
#ifdef CORE_IMPORT_METRICS
        core::diagnostic_log("NUI_SCENE_SKIP_CURSOR frame=%llu\n",update);
#endif
    }
    start_held=start;
    static core::MenuHand menu_hand;
    // Mouse (live/menu_pointer.h): a new position puts the hand where the title's cursor lands on it, and selection is
    // the game's own (rest until the button fills). A page or dialog change after that parks the hand, so the cursor
    // does not choose what the next page has under it (upstream Issue #217). The stick takes over from where it is.
    static uint32_t pointer_serial=0, pointed_page=0;
    static bool pointed=false, pointed_dialog=false;
    // Not in a race, the pause ring included: the ring's cursor is its own (82455EB8 does not run there) and maps the
    // hand otherwise, so a pointing mouse moved it upside down (2026-11-28); until that cursor is found, the pad and the
    // keyboard work the pause ring.
    const bool race_menu_up=false;
    if (live_input() && (!racing || race_menu_up) && pad.connected) {
        const auto pointer=core::live::menu_pointer::read();
        // The page and dialog over the same half second as menu_recent: a page that does not update every input update
        // must not read as a page change (that parked the hand again and again).
        const uint32_t page=update-menu_page_update.load()<=30 ? menu_page_now.load() : 0;
        const bool dialog=dialog_recent;
        // Only a menu page or dialog takes the mouse: on the title and in scenes a resting hand would fill SKIP.
        const bool menu_owned=menu_recent || dialog_recent;
        if (pointer.serial!=pointer_serial && !menu_owned) {
            pointer_serial=pointer.serial;
            if (pointed) { menu_hand.park(); pointed=false; }
        } else if (pointer.serial && pointer.serial!=pointer_serial) {
            pointer_serial=pointer.serial;
            const auto at=core::live::menu_pointer::hand_for_cursor(pointer.x,pointer.y);
            menu_hand.point(at[0],at[1]); pointed=true; pointed_page=page; pointed_dialog=dialog;
        } else if (pointed && (core::right_stick_moved(pad) || !menu_hand.active())) pointed=false;
        else if (pointed && (page!=pointed_page || dialog!=pointed_dialog)) {
            // Upstream park_pointed (nui_skeleton.cpp): the raised hand goes to the top-left corner, clear of buttons
            // (cursor about 60, 50), and stays up, so the next page shows its cursor at once.
            menu_hand.point(-0.046f,0.526f); pointed=false;
            core::diagnostic_log("NUI_POINTER parked page=0x%08X dialog=%u\n",page,unsigned(dialog));
        }
    } else pointed=false;
    pointer_snap.store(pointed ? (uint64_t(1)<<63)|(core::live::menu_pointer::packed.load(std::memory_order_relaxed)&0xFFFFFFFFFFFFull) : 0,std::memory_order_relaxed);
    // A mouse pointing at a menu over a race raises the menu hand there too (else the hands keep their race pose).
    const bool hand_racing=racing && !(race_menu_up && pointed);
    const auto* hand=live_input() ? menu_hand.update(pad,uint64_t(elapsed),hand_racing) : nullptr;
    // A page with no cursor yet (right-hand cursor state 2, [[manager+96]+112]+116+100) shows one only for a hand raised
    // from below, so a pointing mouse lowers the hand for 6 frames and raises it for half a second before it goes where
    // the mouse points (upstream docs/touch-cursor.md: point_right, lower_first_).
    {
        static unsigned raise=0; // 0 idle; 1..6 lowered; 7..21 raised; then the pointed hand
        static constexpr std::array<float,3> lowered{0.25f,-0.15f,2.45f}, raised{0.175f,0.45f,2.25f};
        uint32_t state=0;
        if (const uint32_t manager=cursor_manager.load(std::memory_order_relaxed); pointed && manager) {
            auto& memory=*guest_thread->memory;
            const auto word=[&](uint32_t at) { return memory.is_committed(at,4) ? uint32_t(core::load(at,4)) : 0u; };
            const uint32_t owner=word(manager+96), hands=owner ? word(owner+112) : 0;
            state=hands ? word(hands+116+100) : 0;
        }
        if (!pointed) raise=0;
        else if (raise==0 && state==2) { raise=1; core::diagnostic_log("NUI_POINTER raise\n"); }
        if (raise) {
            hand=raise<=6 ? &lowered : &raised;
            if (++raise>21) raise=0;
        }
    }
    static core::RaceHands race_hands;
    const auto& arms=race_hands.update(pad,uint64_t(elapsed));
    const auto relay=relay_enabled() ? relay_swap.frame() : core::RelaySwap::Frame{};
    if (relay.forget) {
        enrollment.store(0xFFFFFFFFu);
        core::diagnostic_log("NUI_RELAY_SWAP in tracking_id=%u\n",relay.tracking_id);
    }
    // The second person: not during a race they did not start, and never in a relay.
    const bool second=second_around() && (!racing || two_players.active()) && core::load(0x83E515E7,1)!=3;
    static bool had_second=false;
    if (second!=had_second) {
        had_second=second;
        if (!second) second_enrollment.store(0xFFFFFFFFu);
        core::diagnostic_log("NUI_SECOND_PLAYER present=%u\n",unsigned(second));
    }
    std::array<uint8_t,core::skeleton_size> bytes;
    core::kinect::StandIn stand_in;
    if (!second && core::kinect::stand_in(stand_in)) {
        // The pad plays for the player the sensor sees (nui_kinect.h): that body's tracking id, enrollment and slot,
        // so the title keeps its player and cursor across the switch.
        bytes=core::skeleton_frame(pad,++sensor_frame,uint64_t(elapsed),stand_in.enrollment,hand_racing,scene_cursor,hand,live_input() ? &arms : nullptr,stand_in.tracking_id);
        if (stand_in.slot) {
            constexpr size_t slot_size=448, first=48;
            std::copy_n(bytes.begin()+first,slot_size,bytes.begin()+first+stand_in.slot*slot_size);
            std::fill_n(bytes.begin()+first,slot_size,uint8_t(0));
        }
    } else if (!second) bytes=core::skeleton_frame(relay.present ? pad : core::PadState{},++sensor_frame,uint64_t(elapsed),enrollment.load(),hand_racing,scene_cursor,hand,live_input() ? &arms : nullptr,relay.tracking_id);
    else {
        static core::MenuHand second_menu_hand;
        static core::RaceHands second_race_hands;
        auto other=core::input_script()->poll(1).state;
        other.connected=true; // A lost pad in a race is a neutral player, not a player gone.
        const auto* other_hand=live_input() ? second_menu_hand.update(other,uint64_t(elapsed),racing) : nullptr;
        const auto& other_arms=second_race_hands.update(other,uint64_t(elapsed));
        const auto* first_arms=live_input() ? &arms : nullptr;
        const auto* second_arms=live_input() ? &other_arms : nullptr;
        if (second_reversed()) {
            bytes=core::skeleton_frame(other,++sensor_frame,uint64_t(elapsed),enrollment.load(),racing,false,other_hand,second_arms);
            core::skeleton_second_slot(bytes,pad,second_enrollment.load(),racing,hand,first_arms);
        } else {
            bytes=core::skeleton_frame(pad,++sensor_frame,uint64_t(elapsed),enrollment.load(),racing,scene_cursor,hand,first_arms);
            core::skeleton_second_slot(bytes,other,second_enrollment.load(),racing,other_hand,second_arms);
        }
    }
    guest_thread->memory->write(frame,bytes.data(),bytes.size());
    ctx.r3.u64=0;
}
PPC_FUNC(sub_82764620) {
    UNSCRIPTED(sub_82764620);
    if (ctx.r4.u32 || !ctx.r3.u32) { ctx.r3.u64=0x80070057u; return; }
    const uint32_t tracking_id=ctx.r3.u32, callback=ctx.r5.u32, context=ctx.r6.u32;
    if (ctx.r1.u32<0x500) throw std::runtime_error("invalid NUI callback stack");
    const uint32_t message=(ctx.r1.u32-0x400)&~15u;
    checked(message-0x100,0x120);
    core::zero(message,32);
    core::store(message,1,4); core::store(message+4,tracking_id,4);
    // Upstream nui_hooks.cpp:1142-1145: the next racer of a relay (3, 4, ...) is an unenrolled guest.
    uint32_t identified;
    if (core::kinect::sensor_id(tracking_id)) identified=core::kinect::identify(tracking_id,bool(core::profile_for(0)));
    else {
        identified=tracking_id==1 && core::profile_for(0) ? 0 : 0xFFFFFFFEu;
        (tracking_id==2 ? second_enrollment : enrollment).store(identified);
    }
    core::store(message+12,identified,4);
    if (callback) {
        const PPCContext saved=ctx;
        ctx.r3.u64=context; ctx.r4.u64=message; ctx.r1.u64=message-0x100;
        try { core::call_indirect(ctx,base,callback); }
        catch (...) { ctx=saved; throw; }
        ctx=saved;
    }
    if (identified==0) core::diagnostic_log("NUI_IDENTITY tracking_id=%u enrollment=0\n",tracking_id);
    else core::diagnostic_log("NUI_IDENTITY tracking_id=%u enrollment=guest\n",tracking_id);
    ctx.r3.u64=0x8000000Au;
}
PPC_FUNC(sub_82494658) {
    const uint32_t input=ctx.r3.u32;
    core_original_sub_82494658(ctx,base);
    if (!core::input_script()) return;
    // Achievement UI sound: 8222FA18(player, bank, cue), the guest dialog's confirm/cancel.
    if (const uint32_t sound=core::ach_hooks::take_sound()) {
        const uint32_t player=uint32_t(core::load(0x83E52E18,4));
        if (player && guest_thread->memory->is_committed(player,4))
            guest_call(ctx,base,sub_8222FA18,player,core::ach_hooks::sound_bank(sound),core::ach_hooks::sound_cue(sound));
    }
    ++input_updates;
    const auto pad=core::input_script()->poll(0).state;
    const auto buttons=pad.buttons;
    const auto menu_now=[&] { return !racing_now() || (menu_manager && input_updates-menu_manager_update<=2) ||
        (ring_update.load() && input_updates-ring_update.load()<=30); };
    pressed=live_input() ? menu_pad.update(pad,menu_now(),core::logic_rate()) : buttons&~previous_buttons;
    previous_buttons=buttons;
    // START or B on the race pause ring activates its Cancel button (B in Photo Mode still only leaves Photo Mode).
    if(core::photo_ring::cancel_pause(ctx,base,pad.connected && (buttons&(0x10|0x2000)),core::live::photo::mode.active.load()))
        pressed&=uint16_t(~(0x10|0x2000));
    second_pressed=second_around() ? second_menu_pad.update(core::input_script()->poll(1).state,menu_now(),core::logic_rate()) : 0;
    if (relay_enabled()) {
        const bool relay=core::load(0x83E515E7,1)==3;
        uint32_t racer=0, racer_state=~0u;
        if (relay && (racer=uint32_t(core::load(0x83E53160,4))) && guest_thread->memory->is_committed(racer+0x1C4,4))
            racer_state=uint32_t(core::load(racer+0x1C4,4));
        // "Swap out with the next player": the menu manager's +0x68 bit 8 (82454334 then only updates its rings).
        const bool menu_asks=relay && menu_manager && input_updates-menu_manager_update<=2 && (core::load(menu_manager+0x68,4)&8);
        using Event=core::RelaySwap::Event;
        const Event event=relay_swap.update(pressed,relay,racing_now(),racer_state,menu_asks);
        if (event==Event::gate) core::diagnostic_log("NUI_RELAY_GATE waiting\n");
        else if (event==Event::swap) {
            pressed&=uint16_t(~(0x1000|0x20)); // The swap, not an "ok".
            core::diagnostic_log("NUI_RELAY_SWAP out racing=%u\n",unsigned(racing_now()));
        } else if (event==Event::left) {
            // The first player is back, no longer a guest; the title has no reason to ask again.
            enrollment.store(core::profile_for(0) ? 0 : 0xFFFFFFFEu);
            core::diagnostic_log("NUI_RELAY_LEFT\n");
        }
    }
    uint16_t spoken=pressed;
    // A left click where no menu page, ring or dialog is up (the title waiting for START, a story scene) is START, as
    // a touch is upstream (nui_hooks.cpp:656-664); in the menus the mouse points instead (menu_pointer.h).
    {
        static bool was_held=false;
        const bool held=core::live::menu_pointer::held.load();
        const bool menu=input_updates-menu_page_update.load()<=30 || (ring_update.load() && input_updates-ring_update.load()<=30) ||
            (dialog_seen.load() && input_updates-dialog_update.load()<=30) || (menu_manager && input_updates-menu_manager_update<=30);
        if (live_input() && held && !was_held && !menu && !racing_now()) {
            spoken|=0x10;
            core::diagnostic_log("NUI_POINTER click=start\n");
        }
        was_held=held;
    }
    // The Kinect Pause Gesture held (nui_kinect.h): START in a race, which the title hears as "pauseopen"; dropped if a
    // menu is up by now, where START would answer it instead (upstream nui_hooks.cpp:1522-1528).
    if (core::kinect::take_pause() && racing_now() && !(menu_manager && input_updates-menu_manager_update<=2) &&
        !(ring_update.load() && input_updates-ring_update.load()<=30)) spoken|=0x10;
    // The game hears one word a frame from nobody in particular: in a two-player race the second pad pauses and runs the
    // pause menu too (upstream nui_hooks.cpp:1427-1431).
    if (two_players.active() && racing_now()) spoken|=uint16_t(second_pressed&(0x10|0x1000|0x2000|0x4000|1|2));
    if (hud_enabled()) {
        const uint32_t race=uint32_t(core::load(0x83E52F8C,4));
        // A menu, ring, dialog or the pause over the race owns the D-pad.
        const bool menu=(pressed&1) && ((menu_manager && input_updates-menu_manager_update<=2) ||
            (ring_update.load() && input_updates-ring_update.load()<=30) ||
            (dialog_seen && input_updates-dialog_update<=30) || race_paused(race));
        if (hud_toggle.update(pressed,pad.ly,race,menu)) {
            pressed&=uint16_t(~1); spoken&=uint16_t(~1);
            core::diagnostic_log("NUI_HUD_TOGGLE hidden=%u\n",unsigned(hud_toggle.hidden()));
        }
    }
    // X with the right stick out speeds up the hand cursor; it is not the word "next" then.
    if (live_input() && core::right_stick_moved(pad)) spoken&=uint16_t(~0x4000);
    // Upstream: a recent hand-only dialog owns its answer buttons for two updates.
    if (dialog_seen && input_updates-dialog_update<=2)
        spoken&=uint16_t(~(0x1000 | (live_input() ? 0 : 0x4000) | (dialog_layout==4 ? 0x2000 : 0)));
    if (live_input() && (pressed&0x2000) && menu_manager && input_updates-menu_manager_update<=2) {
        menu_buttons(menu_manager,[&](uint32_t button) {
            if (core::load(button+288,4)!=31) return true;
            spoken&=uint16_t(~0x2000); return false;
        });
    }
    if (core::ach_hooks::mydata_active.load(std::memory_order_acquire) || core::live::photo::mode.active.load(std::memory_order_relaxed)) {
        checked(input,5452); pending_word.clear(); core::zero(input+5440,12); return;
    }
    if (pending_word.empty()) pending_word=core::pad_speech(spoken,live_input() ? racing_now() : race_begin.load());
    if (pending_word.empty()) return;
    checked(input,5452);
    auto& memory=*guest_thread->memory;
    if (!memory.is_committed(words,4096)) memory.commit(words,4096);
    constexpr uint32_t scratch=words+4096-64;
    for (unsigned i=0;i<pending_word.size();++i) core::store(scratch+i*2,uint8_t(pending_word[i]),2);
    core::store(scratch+uint32_t(pending_word.size())*2,0,2);
    core::store(input+5440,scratch,4); core::store(input+5444,0x3F800000,4); core::store(input+5448,2,4);
    core::diagnostic_log("INPUT_SAY tick=%llu word=%s\n",input_tick.load()-input_step_ticks,pending_word.c_str());
    pending_word.clear();
}
PPC_FUNC(sub_823EF348) {
    UNSCRIPTED(sub_823EF348);
    const uint32_t dialog=ctx.r3.u32;
    checked(dialog,128);
    const uint32_t layout=uint32_t(core::load(dialog+124,4));
    if (ctx.r4.u32) {
        dialog_update=input_updates.load(); dialog_layout=layout; dialog_seen=true;
        if (dialog!=last_dialog || layout!=last_layout) {
            last_dialog=dialog; last_layout=layout;
            core::diagnostic_log("NUI_DIALOG_SEEN dialog=0x%08X layout=%u lr=0x%08X\n",dialog,layout,uint32_t(ctx.lr));
        }
    }
    const int slot=ctx.r4.u32 ? core::dialog_choice(pressed,layout,live_input()) : -1;
    if (slot<0) { core_original_sub_823EF348(ctx,base); return; }
    pressed=0;
    const PPCContext saved=ctx;
    // Guest 823EF348 plays 8222FA18(player, 16, slot==1 ? 8 : 1): bank 16, cue 8 (cancel) or 1 (confirm).
    // CORE_DIALOG_SOUND_LEGACY=1 restores the old (bank, cue) = (slot==1 ? 8 : 16, 1) call.
    static const bool legacy_sound=[] { const char* v=std::getenv("CORE_DIALOG_SOUND_LEGACY"); return v && std::string_view(v)=="1"; }();
    ctx.r3.u64=core::load(0x83E52E18,4);
    if (legacy_sound) { ctx.r4.u64=slot==1 ? 8 : 16; ctx.r5.u64=1; }
    else { ctx.r4.u64=16; ctx.r5.u64=slot==1 ? 8 : 1; }
    try { sub_8222FA18(ctx,base); }
    catch (...) { ctx=saved; throw; }
    ctx=saved;
    core::diagnostic_log("NUI_DIALOG_CHOICE dialog=0x%08X slot=%d\n",dialog,slot);
    ctx.r3.u64=uint64_t(slot);
}
PPC_FUNC(sub_82438930) {
    UNSCRIPTED(sub_82438930);
    const uint32_t box=uint32_t(core::load(0x83E52F88,4));
    // A real Kinect's bodies are the title's to read, as on the console: no pad body, so pad_racing() stays false.
    // Once a race has had the sensor's player it keeps them until the race ends or the pad is used: a body the sensor
    // loses for a moment (a lean, a jump) must not swap the racer's record under the title (the user, 2026-12-01: the
    // race's HUD went away while the race went on, playing with a Kinect).
    const bool race_flag=core::load(0x83E52F8C,4)!=0;
    static bool race_kinect=false;
    {
        const bool was=race_kinect;
        if (!race_flag) race_kinect=false;
        else if (core::kinect::tracking()) race_kinect=true;
        else if (core::kinect::manual()) race_kinect=false;
        if (race_kinect!=was) core::diagnostic_log("NUI_RACE_BODY source=%s\n",race_kinect ? "kinect" : "pad");
    }
    const bool racing=race_flag && !race_kinect;
    if (box) {
        checked(box,124);
        const uint32_t current=uint32_t(core::load(box+120,4));
        if (racing) {
            auto& memory=*guest_thread->memory;
            if (!memory.is_committed(body,0x2000)) memory.commit(body,0x2000);
            if (box!=active_box || current!=body) { active_box=box; original_body=current; }
            // No player bound (82222D24, nobody tracked: a relay swap): nothing to stand in for. The binding (82222BF4)
            // reads the record's +768, so an empty record must not go there; the game binds the next racer itself.
            if (original_body) {
                std::array<uint8_t,core::race_body_size> bytes{};
                memory.read(original_body,bytes.data(),bytes.size());
                race_input.write(bytes);
                memory.write(body,bytes.data(),bytes.size()); core::store(box+120,body,4);
            }
        } else if (box==active_box && current==body) core::store(box+120,original_body,4);
    }
    if (!racing) { active_box=0; original_body=0; }
    core_original_sub_82438930(ctx,base);
    // The second player's own record: the game built it and fills it in this update; the pad's fields go over it.
    if (two_players.active() && box && racing) {
        const uint32_t record=uint32_t(core::load(box+124,4));
        if (record && record!=body && guest_thread->memory->is_committed(record,core::race_body_size)) {
            std::array<uint8_t,core::race_body_size> bytes{};
            guest_thread->memory->read(record,bytes.data(),bytes.size());
            second_input.write(bytes);
            guest_thread->memory->write(record,bytes.data(),bytes.size());
        }
    }
}

PPC_FUNC(sub_8246A6D0) {
    if (!live_input()) { core_original_sub_8246A6D0(ctx,base); return; }
    checked(ctx.r3.u32,4);
    const auto player=core::load(ctx.r3.u32,4);
    ring_update.store(input_updates.load());
    const uint32_t ring_object=ctx.r3.u32;
    core_original_sub_8246A6D0(ctx,base);
    // Diagnostic (CORE_RING_SCAN=1): every 20 ring updates, the ring object's address and the float pairs within 64 KB
    // of it that changed (to find the pause ring's cursor), with the mouse's layout point.
    static const bool ring_scan=[] { const char* v=std::getenv("CORE_RING_SCAN"); return v && *v=='1'; }();
    if (ring_scan) {
        static unsigned calls=0;
        if (++calls%20==0) {
            auto& memory=*guest_thread->memory;
            const auto mouse=core::live::menu_pointer::read();
            static std::unordered_map<uint32_t,uint64_t> before;
            std::unordered_map<uint32_t,uint64_t> now;
            char line[1800]; int at=std::snprintf(line,sizeof line,"NUI_RING_SCAN ring=%08X player=%u mouse=%.1f,%.1f racing=%u",
                ring_object,unsigned(player),mouse.x,mouse.y,unsigned(racing_now()));
            int found=0;
            const uint32_t from=(ring_object&~0xFFFu)-0x8000, to=(ring_object&~0xFFFu)+0x8000;
            for (uint32_t page=from;page<to;page+=0x1000) {
                if (!memory.is_committed(page,0x1000)) continue;
                for (uint32_t a=page;a<page+0x1000-8;a+=4) {
                    const uint64_t pair=(uint64_t(core::load(a,4))<<32)|uint32_t(core::load(a+4,4));
                    const float v=std::bit_cast<float>(uint32_t(pair>>32)), w=std::bit_cast<float>(uint32_t(pair));
                    if (!(std::fabs(v)<4000 && std::fabs(w)<4000) || (v==0 && w==0)) continue;
                    now[a]=pair;
                    const auto old=before.find(a);
                    if (old!=before.end() && old->second!=pair && found<30) {
                        at+=std::snprintf(line+at,sizeof line-at," %+d=%g,%g",int(a-ring_object),v,w); ++found;
                    }
                }
            }
            before=std::move(now);
            if (found) core::diagnostic_log("%s\n",line);
        }
    }
    // The ring's first word is its player: 0 or 1 the first, 2 the second (upstream nui_hooks.cpp:1578-1584). In a race (the
    // pause menu) the first player's ring takes either pad.
    if (player>2 || ctx.r3.u32) return;
    uint16_t* buttons=player==2 ? &second_pressed : &pressed;
    if (player<2 && !core::ring_step(*buttons) && two_players.active()) buttons=&second_pressed;
    const int step=core::ring_step(*buttons);
    if (!step) return;
    *buttons&=uint16_t(~12);
    ctx.r3.s64=step;
}
PPC_FUNC(sub_82456700) {
    if (live_input() && servicing_manager==ctx.r3.u32) { if (ctx.r4.u32==0) menu_serviced=true; else if (ctx.r4.u32==1) second_serviced=true; }
    core_original_sub_82456700(ctx,base);
}
// The menu cursor of the first player's right hand: [[manager+96]+112] + 116. +40/+44 is where the buttons are hit,
// +56/+60 the drawer's last point (the trail's direction), +80/+84 the position 82455EB8 moves on by the hand's motion
// (the title's own easing), and the +12 object's +88/+92 the whole-pixel point the control orb is drawn at (found by
// scans, 2026-11-28).
static uint32_t cursor_hands(uint32_t manager) {
    auto& memory=*guest_thread->memory;
    const auto word=[&](uint32_t at) { return memory.is_committed(at,4) ? uint32_t(core::load(at,4)) : 0u; };
    const uint32_t owner=manager ? word(manager+96) : 0, hands=owner ? word(owner+112) : 0;
    return hands && memory.is_committed(hands+116,116) ? hands : 0;
}
static void store_point(uint32_t at,float x,float y) {
    core::store(at,std::bit_cast<uint32_t>(x),4); core::store(at+4,std::bit_cast<uint32_t>(y),4);
}
// How much the orb (and its trail) eases after where it is headed, per input update: CORE_MOUSE_SMOOTHING for a
// pointing mouse (0 by default: it is where the mouse is) and CORE_KINECT_SMOOTHING for a real Kinect's player, whose
// point comes straight from the joints (30 by default: 0 shows every shake of the body). 0..100; 100 keeps 3% of the way each update (the user,
// 2026-11-28: each set apart; the trail follows the orb, the buttons answer the mouse at once).
static float smoothing_step(const char* name,float fallback) {
    const char* text=std::getenv(name);
    const float value=text && *text ? std::clamp(float(std::atof(text)),0.0f,100.0f) : fallback;
    return std::pow(0.03f,value/100.0f);
}
namespace {
struct Orb { bool valid=false; float x=0,y=0; uint64_t update=~0ull; };
Orb orb;
std::atomic<uint64_t> orb_draw{0}; // bit 63: the drawer puts the trail at the orb; x, y in 1/16 px
}
// A pointing mouse: the buttons are hit where it is (+40, and +80 so the title moves on from there).
static void snap_cursor(uint32_t manager) {
    const uint64_t snap=pointer_snap.load(std::memory_order_relaxed);
    const uint32_t hands=(snap>>63) ? cursor_hands(manager) : 0;
    if (!hands) return;
    const float x=float((snap>>24)&0xFFFFFF)/16, y=std::min(float(snap&0xFFFFFF)/16,708.0f);
    store_point(hands+116+40,x,y);
    store_point(hands+116+80,x,y);
}
// After the title's cursor update: the orb heads for the mouse, or for the title's own point with a Kinect, eased by
// the smoothing chosen for that input, once an input update.
static void orb_update(uint32_t manager) {
    static const float mouse_step=smoothing_step("CORE_MOUSE_SMOOTHING",0), kinect_step=smoothing_step("CORE_KINECT_SMOOTHING",30);
    const uint64_t snap=pointer_snap.load(std::memory_order_relaxed);
    float kx=0,ky=0;
    const bool pointing=snap>>63, kinect=!pointing && core::kinect::tracking() && core::kinect::hand_point(kx,ky);
    static int source=-1;
    if (const int now=pointing ? 1 : kinect ? 2 : 0; now!=source) {
        source=now;
        core::diagnostic_log("NUI_ORB source=%s step=%.3f\n",now==1 ? "mouse" : now==2 ? "kinect" : "game",
                             now==1 ? mouse_step : now==2 ? kinect_step : 1.0f);
    }
    const uint32_t hands=pointing || kinect ? cursor_hands(manager) : 0;
    auto& memory=*guest_thread->memory;
    const uint32_t ui=hands ? uint32_t(core::load(hands+116+12,4)) : 0;
    if (!hands || !ui || !memory.is_committed(ui+88,8)) { orb.valid=false; orb_draw.store(0,std::memory_order_relaxed); return; }
    const auto f=[&](uint32_t at) { return std::bit_cast<float>(uint32_t(core::load(at,4))); };
    float tx=f(hands+116+80), ty=f(hands+116+84);
    if (pointing) { tx=float((snap>>24)&0xFFFFFF)/16; ty=std::min(float(snap&0xFFFFFF)/16,708.0f); snap_cursor(manager); }
    else {
        // A Kinect: CORE_KINECT_FILTER 0..100 goes from the point straight from the joints (0, the default) to the
        // title's own (100: its filtering and motion), by that share. Higher is steadier and slower, as with
        // CORE_KINECT_SMOOTHING (the user, 2026-11-28: both settings the same way round).
        static const float response=[] { const char* v=std::getenv("CORE_KINECT_FILTER");
            return v && *v ? 1.0f-std::clamp(float(std::atof(v)),0.0f,100.0f)/100 : 1.0f; }();
        tx+=(kx-tx)*response; ty+=(ky-ty)*response;
    }
    if (!orb.valid) { orb={true,float(int32_t(core::load(ui+88,4))),float(int32_t(core::load(ui+92,4))),~0ull}; }
    if (const uint64_t now=input_updates.load(); now!=orb.update) {
        const float step=pointing ? mouse_step : kinect_step;
        orb.x+=(tx-orb.x)*step; orb.y+=(ty-orb.y)*step; orb.update=now;
    }
    // A Kinect's buttons are hit where its orb is (eased: a body shakes); the title moves on from there.
    if (kinect) { store_point(hands+116+40,orb.x,orb.y); store_point(hands+116+80,orb.x,orb.y); }
    core::store(ui+88,uint32_t(int32_t(std::lround(orb.x))),4);
    core::store(ui+92,uint32_t(int32_t(std::lround(orb.y))),4);
    orb_draw.store((uint64_t(1)<<63)|(uint64_t(std::lround(std::clamp(orb.x,0.0f,1280.0f)*16))<<24)|
                   uint64_t(std::lround(std::clamp(orb.y,0.0f,720.0f)*16)),std::memory_order_relaxed);
}
// The menu cursor's drawer (vtable 821A8B5C): for each hand's cursor ([this+36] + 116 per hand) it puts the glowing
// trail at +40/+44 (82452E00) and keeps that point at +56/+60 for the next frame's direction. While the orb is ours the
// trail is put where the orb is, so it follows the orb, not the pointer.
ORIGINAL(sub_8244BCB8);
PPC_FUNC(sub_8244BCB8) {
    const uint64_t draw=orb_draw.load(std::memory_order_relaxed);
    if ((draw>>63) && guest_thread->memory->is_committed(ctx.r3.u32+36,4)) {
        const uint32_t hands=uint32_t(core::load(ctx.r3.u32+36,4));
        if (hands && guest_thread->memory->is_committed(hands+116+40,8))
            store_point(hands+116+40,float((draw>>24)&0xFFFFFF)/16,float(draw&0xFFFFFF)/16);
    }
    core_original_sub_8244BCB8(ctx,base);
}
// The menu cursor update (from 824560A8): each hand's cursor moves on by the hand's motion (+80, then +40 and the orb's
// point). Then the mouse or the chosen smoothing takes over (orb_update).
ORIGINAL(sub_82455EB8);
PPC_FUNC(sub_82455EB8) {
    // Its own manager (r3: the player's cursor owner is [r3+96+4*player]), not the last menu page's: the race's pause
    // menu has another (the user, 2026-11-28: the mouse moved the pause cursor upside down and not sideways).
    const uint32_t manager=ctx.r3.u32, player=ctx.r4.u32, hand=ctx.r5.u32;
    core_original_sub_82455EB8(ctx,base);
    if (player==0 && hand==1) { cursor_manager.store(manager,std::memory_order_relaxed); orb_update(manager); }
}PPC_FUNC(sub_824578F0) {
    if (ctx.r3.u32<36) throw std::runtime_error("invalid menu manager");
    const uint32_t manager=ctx.r3.u32-36;
    checked(manager,504);
    menu_manager=manager; menu_manager_update=input_updates.load();
    if (core::ach_hooks::mydata_active.load(std::memory_order_acquire) || core::live::photo::mode.active.load(std::memory_order_relaxed)) { ctx.r3.u64=0; return; }
    if (!live_input()) { core_original_sub_824578F0(ctx,base); return; }
    const auto page=guest_call(ctx,base,sub_82457348,manager,0);
    if (page) { menu_page_now.store(page); core::input_menu_page(); }
    // A two-player page (83E515FB) hears no words: each pad's A takes the front item of its player's ring (+308 bit 0x8000)
    // the way the game's own confirm does, through the player's pending slot +128 and 82460668, and its B is the player's
    // way back (upstream nui_hooks.cpp:1738-1779, docs/two-players.md).
    const bool two_page=second_around() && core::load(0x83E515FB,1);
    if (two_page) for (uint32_t player=0;player<2;++player) {
        uint16_t& buttons=player ? second_pressed : pressed;
        if (!(buttons&0x3000)) continue;
        const auto own=guest_call(ctx,base,sub_82457348,manager,player);
        if (!own || ((core::load(own+320,4)>>4)&1)!=player) continue;
        if ((buttons&0x1000) && !core::load(manager+136+4*player,4)) {
            uint32_t front=0;
            page_buttons(own,[&](uint32_t button) { if (core::load(button+308,4)&0x8000) front=button; return !front; });
            if (front) {
                buttons&=uint16_t(~0x1000);
                core::store(manager+128+4*player,front,4);
                guest_call(ctx,base,sub_82460668,manager,front,player);
                core::diagnostic_log("NUI_MENU_CONFIRM player=%u\n",player);
            }
        }
        if (buttons&0x2000) {
            buttons&=uint16_t(~0x2000);
            if (guest_call(ctx,base,sub_8245B130,manager)&255) guest_call(ctx,base,sub_824603B8,manager,player);
        }
    }
    if (pressed&0x2000) {
        uint32_t back=0;
        menu_buttons(manager,[&](uint32_t button) { if (core::load(button+288,4)==31) back=button; return !back; });
        if (back) {
            pressed&=uint16_t(~0x2000);
            const auto owner=uint32_t(core::load(back+280,4));
            if (guest_call(ctx,base,sub_8245B130,owner)&255) {
                const auto back_page=uint32_t(core::load(back+284,4)); checked(back_page,324);
                guest_call(ctx,base,sub_824603B8,owner,uint32_t(core::load(back_page+320,4)>>4)&1);
            }
        }
    }
    if ((pressed&0x1000) && page) {
        uint32_t hand_only=0;
        bool spoken=false;
        page_buttons(page,[&](uint32_t button) {
            if (core::load(button+308,4)&0x800000) spoken=true;
            else if (!hand_only && core::load(button+312,4)==2) hand_only=button;
            return true;
        });
        if (hand_only && !spoken) {
            pressed&=uint16_t(~0x1000);
            core::store(manager+128,hand_only,4);
            guest_call(ctx,base,sub_82460668,manager,hand_only,0);
        }
    }
    if (pressed&0x8000) {
        uint32_t command=0;
        menu_buttons(manager,[&](uint32_t button) {
            if (core::load(button+492,4)&0x01000000) command=core::menu_shortcut_command(uint32_t(core::load(button+288,4)));
            return !command;
        });
        if (command) {
            pressed&=uint16_t(~0x8000);
            guest_call(ctx,base,sub_82454848,manager,0,3,command);
            guest_call(ctx,base,sub_8222FA18,uint32_t(core::load(0x83E52E18,4)),18,8);
        }
    }
    const auto action=[&] { return core::MenuAction{uint32_t(core::load(manager+488,4)),
        uint32_t(core::load(manager+496,4)),uint32_t(core::load(manager+500,4))}; };
    const auto before=action();
    // The second player's delayed action sits next to the first's (+488+16*player).
    const auto second_action=[&] { return core::MenuAction{uint32_t(core::load(manager+504,4)),
        uint32_t(core::load(manager+512,4)),uint32_t(core::load(manager+516,4))}; };
    const auto second_before=two_page ? second_action() : core::MenuAction{};
    const auto previous_manager=servicing_manager;
    const bool previous_serviced=menu_serviced;
    servicing_manager=manager; menu_serviced=false; second_serviced=false;
    snap_cursor(manager);
    try { core_original_sub_824578F0(ctx,base); }
    catch (...) { servicing_manager=previous_manager; menu_serviced=previous_serviced; throw; }
    snap_cursor(manager);
    const bool serviced=menu_serviced;
    servicing_manager=previous_manager; menu_serviced=previous_serviced;
    if (menu_progress.update(manager,before,action(),serviced,core::logic_rate())) guest_call(ctx,base,sub_82456700,manager,0);
    if (two_page && second_menu_progress.update(manager,second_before,second_action(),second_serviced,core::logic_rate())) guest_call(ctx,base,sub_82456700,manager,1);
}
PPC_FUNC(sub_82463808) {
    const uint32_t manager=ctx.r3.u32;
    core_original_sub_82463808(ctx,base);
    if (!live_input()) return;
    static uint32_t last_manager=0, busy=0, busy_rate=1;
    const unsigned rate=core::logic_rate();
    if (rate!=busy_rate) { busy=uint32_t(uint64_t(busy)*rate/busy_rate); busy_rate=rate; }
    if (manager!=last_manager || !(ctx.r3.u32&255)) busy=0;
    last_manager=manager;
    if ((ctx.r3.u32&255) && ++busy>=120*rate) ctx.r3.u64=0;
}
PPC_FUNC(sub_82764728) {
    if (live_input() && ctx.r3.u32>=8 && ctx.r4.u32 && ctx.lr>=0x82491458 && ctx.lr<0x82491C78) {
        checked(ctx.r4.u32,8); core::store(ctx.r4.u32,254,4); core::store(ctx.r4.u32+4,0,4); ctx.r3.u64=0; return;
    }
    core_original_sub_82764728(ctx,base);
}

namespace {
void live_detector(PPCContext& ctx,uint8_t* base,uint32_t address) {
    const uint32_t detector=ctx.r3.u32, source=ctx.r4.u32, results=ctx.r5.u32;
    checked(detector,96); checked(results,16);
    const unsigned index=address==0x822CD3F0 ? 12 : 8;
    const uint64_t entry=core::load(results,4)+core::load(results+index,4)*84;
    if (entry>GuestMemory::size-84) throw std::runtime_error("invalid race detector result");
    checked(uint32_t(entry),84);
    std::array<uint8_t,96> state;
    std::array<uint8_t,84> output;
    std::array<uint8_t,108> input{};
    std::array<uint8_t,8> shared{};
    auto& memory=*guest_thread->memory;
    memory.read(detector,state.data(),state.size()); memory.read(uint32_t(entry),output.data(),output.size());
    if (address==0x822CAC90) { checked(source,108); memory.read(source,input.data(),input.size()); }
    if (address==0x822CDEE0) { checked(results,80); memory.read(results+72,shared.data(),shared.size()); }
    const auto old_state=state;
    const auto old_output=output;
    const auto old_input=input;
    const auto old_shared=shared;
    ctx.r3.u64=(second_source(ctx,base,source) ? second_input : race_input).detect(address,state,output,input,shared);
    if (address==0x822CE118) {
        static uint32_t calls=0, strokes=0;
        if (!calls++) core::diagnostic_log("NUI_SWIM first_call\n");
        if (ctx.r3.u32==1) core::diagnostic_log("NUI_SWIM stroke calls=%u strokes=%u\n",calls,++strokes);
    }
    // Do not replay unrelated snapshot bytes over state another guest consumer may own.
    const auto write_changes=[&](uint32_t address,const auto& before,const auto& after) {
        for (size_t at=0;at<after.size();) {
            if (before[at]==after[at]) { ++at; continue; }
            size_t end=at+1;
            while (end<after.size() && before[end]!=after[end]) ++end;
            memory.write(address+uint32_t(at),after.data()+at,end-at); at=end;
        }
    };
    write_changes(detector,old_state,state); write_changes(uint32_t(entry),old_output,output);
    if (address==0x822CAC90) write_changes(source,old_input,input);
    if (address==0x822CDEE0 && old_shared!=shared) {
        write_changes(results+72,old_shared,shared);
        static uint32_t moves=0;
        if (!(moves++%30)) core::diagnostic_log("NUI_WIPE moves=%u x=%d y=%d\n",moves,int(int16_t(uint16_t(shared[4])<<8|shared[5])),int(int16_t(uint16_t(shared[6])<<8|shared[7])));
    }
}
}
#define LIVE_DETECTOR(name, address) \
    ORIGINAL(name); \
    PPC_FUNC(name) { \
        if (live_input() && pad_racing()) live_detector(ctx,base,address); \
        else core_original_##name(ctx,base); \
    }
LIVE_DETECTOR(sub_822C8650,0x822C8650) LIVE_DETECTOR(sub_822C8778,0x822C8778)
LIVE_DETECTOR(sub_822C9050,0x822C9050) LIVE_DETECTOR(sub_822C9180,0x822C9180)
LIVE_DETECTOR(sub_822C9938,0x822C9938) LIVE_DETECTOR(sub_822C9BF0,0x822C9BF0)
LIVE_DETECTOR(sub_822C9E90,0x822C9E90) LIVE_DETECTOR(sub_822CA518,0x822CA518)
LIVE_DETECTOR(sub_822CA6B0,0x822CA6B0) LIVE_DETECTOR(sub_822CA810,0x822CA810)
LIVE_DETECTOR(sub_822CAC90,0x822CAC90) LIVE_DETECTOR(sub_822CB0B8,0x822CB0B8)
LIVE_DETECTOR(sub_822CB340,0x822CB340) LIVE_DETECTOR(sub_822CB840,0x822CB840)
LIVE_DETECTOR(sub_822CBD28,0x822CBD28) LIVE_DETECTOR(sub_822CBF30,0x822CBF30)
LIVE_DETECTOR(sub_822CC2D0,0x822CC2D0) LIVE_DETECTOR(sub_822CC590,0x822CC590)
LIVE_DETECTOR(sub_822CC8F0,0x822CC8F0) LIVE_DETECTOR(sub_822CCD98,0x822CCD98)
LIVE_DETECTOR(sub_822CD068,0x822CD068) LIVE_DETECTOR(sub_822CD3F0,0x822CD3F0)
LIVE_DETECTOR(sub_822CD638,0x822CD638) LIVE_DETECTOR(sub_822CD960,0x822CD960)
LIVE_DETECTOR(sub_822CDDB0,0x822CDDB0) LIVE_DETECTOR(sub_822CDEE0,0x822CDEE0)
LIVE_DETECTOR(sub_822CE118,0x822CE118)
#undef LIVE_DETECTOR
// Holding hands asks about the team, not one source: the first two racers of [83E52FDC] (+20 count, +36 begin, +40 end),
// each with +108 at 0 or 3, and the hands within reach; +20 bit 0x200 of the result, the answer kept at +76 (822C8E04..
// 822C903C). With two pads the reach is both holding LT. The let-go in 82260660 stays the game's: see the commit message.
PPC_FUNC(sub_822C8D88) {
    static const bool on=switch_on("CORE_TAG_HANDS");
    if (!on || !two_players.active() || !pad_racing()) { core_original_sub_822C8D88(ctx,base); return; }
    const uint32_t detector=ctx.r3.u32, results=ctx.r5.u32;
    checked(detector,80); checked(results,12);
    const auto ready=[&](uint32_t index) {
        auto& memory=*guest_thread->memory;
        const uint32_t team=uint32_t(core::load(0x83E52FDC,4));
        if (!team || !memory.is_committed(team+36,8) || int32_t(core::load(team+20,4))<=int32_t(index)) return false;
        const uint32_t begin=uint32_t(core::load(team+36,4)), end=uint32_t(core::load(team+40,4));
        if (end<=begin || (end-begin)/4<=index) return false;
        const uint32_t racer=uint32_t(core::load(begin+index*4,4));
        if (!racer || !memory.is_committed(racer+108,4)) return false;
        const auto state=core::load(racer+108,4);
        return state==0 || state==3;
    };
    const uint32_t answer=core::tag_hands(ready(0),ready(1),race_input,second_input);
    if (answer==1) {
        const uint64_t entry=core::load(results,4)+core::load(results+8,4)*84;
        if (entry>GuestMemory::size-84) throw std::runtime_error("invalid hold hands result");
        checked(uint32_t(entry),84);
        core::store(uint32_t(entry)+20,core::load(uint32_t(entry)+20,4)|0x200,4);
    }
    static std::atomic<uint32_t> last{0};
    if (last.exchange(answer)!=answer) core::diagnostic_log("NUI_TAG_HANDS held=%u\n",unsigned(answer==1));
    core::store(detector+76,answer,4);
    ctx.r3.u64=answer;
}
// The gesture filters (82299EB0, 822A31F0) first drop the reach flags the player's state does not allow, per side, then
// clear the frame's steering when a reach flag is left. With a pad both sticks are separate hands, so steering stays.
bool ReachKeepsSteeringMidAsmHook() { return live_input() && pad_racing(); }
PPC_FUNC(sub_822CB9B8) {
    if (live_input() && pad_racing()) sub_822C8958(ctx,base);
    else core_original_sub_822CB9B8(ctx,base);
}
