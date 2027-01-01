#include "diagnostics.h"
#include "runtime.h"
#include "input_script.h"
#include "input_runtime.h"
#include "race_observer.h"
#include "race_telemetry.h"
#include "logic_rate.h"
#include "achievement_hooks.h"
#include <cstdio>
#include <vector>
#include <chrono>
#include <bit>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#ifdef CORE_IMPORT_METRICS
#include <unordered_map>
#endif

namespace core {
#ifdef CORE_IMPORT_METRICS
std::atomic<uint64_t> analysis_title{0};
std::atomic<bool> analysis_race{false};
std::atomic<bool> race_load_done{false};
#endif
static std::vector<PPCFunc*> functions;
static const auto clock_start=std::chrono::steady_clock::now();
// Ported from OLD race_gameplay_progress_hooks.cpp (GPL-3.0); input uses the
// same readiness contract, while logging/pacing/timing compile only in metrics.
static std::mutex race_mutex;
static RaceGameplayProgress race_progress;
static const char* telemetry_path() {
    static const char* path=std::getenv("CORE_LOGIC_TELEMETRY");
    return path && *path ? path : nullptr;
}
bool race_telemetry_enabled() { return telemetry_path()!=nullptr; }
static void observe_logic_telemetry(const GameplayProgress& p) {
    static std::ofstream out=[] {
        std::ofstream file(std::filesystem::path(telemetry_path()),std::ios::binary);
        if (!file) throw std::runtime_error("cannot open CORE_LOGIC_TELEMETRY");
        file.exceptions(std::ios::badbit|std::ios::failbit);
        write_race_telemetry_header(file);
        return file;
    }();
    static uint64_t run=0;
    static uint32_t tick=~0u,phase=~0u;
    static GameplayState state=GameplayState::unseen;
    static bool finished=false;
    if (run!=p.run) finished=false;
    const auto sample=read_race_telemetry(p.object,[](uint32_t address,unsigned bytes)->std::optional<uint64_t> {
        if (!address || uint64_t(address)+bytes>0x100000000ull || !guest_thread->memory->is_committed(address,bytes)) return {};
        return bytes<=8 ? load(address,bytes) : 0;
    });
    if (run==p.run && tick==p.tick && phase==p.phase && state==p.state && finished==(sample.valid && sample.finished)) return;
    write_race_telemetry(out,p,sample,std::chrono::duration<double>(std::chrono::steady_clock::now()-clock_start).count());
    if (sample.valid && sample.finished && !finished)
        diagnostic_log("LOGIC_TELEMETRY finish run=%llu game_ms=%.9f rings=%u rank=%u laps=%u\n",
            p.run,sample.finish_ms,sample.rings,sample.rank,sample.lap_count);
    if (run!=p.run || phase!=p.phase || sample.finished!=finished || p.tick%(60*p.logic_rate)==0) out.flush();
    run=p.run; tick=p.tick; phase=p.phase; state=p.state; finished=sample.valid && sample.finished;
#ifdef CORE_IMPORT_METRICS
    if (race_measurement_mode()) {
        if (const char* reason=race_telemetry_stop(p,sample)) {
            // Phase 12 is published before present; retain its completed finish before stopping.
            out.flush();
            if (sample.valid && sample.finished)
                diagnostic_log("RACE_COMPLETE run=%llu game_s=%.9f race_tick=%u source=authoritative_finish\n",
                    p.run,sample.finish_ms/1000,p.race_tick);
            throw std::runtime_error(reason);
        }
    }
#endif
}
#ifdef CORE_IMPORT_METRICS
static bool readable(uint32_t address,uint32_t bytes);
static uint32_t race_object=0;
static void observe_player_progress(const GameplayProgress& p) {
    // OLD out/p0b-hud-timer-contract.txt: controller+88 is the live HUD
    // timer; aggregate record+808 is a finish/event snapshot, not a live clock.
    core::diagnostic_log("PLAYER_PROGRESS record=0x%08X elapsed_ms=%.9f\n",p.controller+48,p.elapsed_ms);
    observe_race_input();
    // Upstream avatar_state.h: first initialized entrant is local P1.
    const uint32_t manager=uint32_t(load(0x83E52FDC,4));
    if (!readable(manager,44)) { core::diagnostic_log("PLAYER_MOTION_UNAVAILABLE source=rider-manager\n"); return; }
    const uint32_t begin=uint32_t(load(manager+36,4)), end=uint32_t(load(manager+40,4));
    if (!begin || end<=begin || (end-begin)%4 || (end-begin)/4>load(manager+20,4) || !readable(begin,end-begin)) {
        core::diagnostic_log("PLAYER_MOTION_UNAVAILABLE source=rider-list\n"); return;
    }
    const uint32_t rider=uint32_t(load(begin,4));
    const uint32_t aggregates=uint32_t(load(0x83E52F84,4));
    if (!readable(rider,3328) || !readable(aggregates,12)) {
        core::diagnostic_log("PLAYER_MOTION_UNAVAILABLE source=rider-or-aggregates\n"); return;
    }
    // Generated 8225CE38 / 823B75D8: rider+3324 selects its aggregate;
    // solo standard aggregate owns exactly one 880-byte rider record.
    const uint32_t first=uint32_t(load(aggregates+4,4)), last=uint32_t(load(aggregates+8,4));
    const uint32_t index=uint32_t(load(rider+3324,4));
    if (!first || last<first || (last-first)%4 || index>=(last-first)/4 || !readable(first,last-first)) {
        core::diagnostic_log("PLAYER_MOTION_UNAVAILABLE source=aggregate-list\n"); return;
    }
    const uint32_t aggregate=uint32_t(load(first+index*4,4));
    if (!readable(aggregate,84) || load(aggregate,4)!=0x821A4CE4) {
        core::diagnostic_log("PLAYER_MOTION_UNAVAILABLE source=solo-aggregate\n"); return;
    }
    const uint32_t record=uint32_t(load(aggregate+76,4));
    if (!readable(record,880) || uint64_t(record)+880!=load(aggregate+80,4) || load(record,4)!=load(rider+2460,4)) {
        core::diagnostic_log("PLAYER_MOTION_UNAVAILABLE source=rider-record\n"); return;
    }
    // Upstream race_boarding.h reads this world position; speed is sampled
    // displacement / game seconds, in guest distance units, not HUD km/h.
    std::array<double,3> position;
    for (unsigned i=0;i<3;++i) position[i]=std::bit_cast<float>(uint32_t(load(rider+288+i*4,4)));
    if (!std::isfinite(position[0]) || !std::isfinite(position[1]) || !std::isfinite(position[2])) {
        core::diagnostic_log("PLAYER_MOTION_UNAVAILABLE source=nonfinite-position\n"); return;
    }
    static uint64_t run=0;
    static uint32_t previous_rider=0;
    static double elapsed=0;
    static std::array<double,3> previous{};
    double speed=0;
    if (run==p.run && previous_rider==rider && p.elapsed_ms>elapsed)
        speed=std::hypot(position[0]-previous[0],position[1]-previous[1],position[2]-previous[2])*1000/(p.elapsed_ms-elapsed);
    run=p.run; previous_rider=rider; elapsed=p.elapsed_ms; previous=position;
    // Generated 8225C9B8 increments +844 at lap crossings and stores lap times.
    core::diagnostic_log("PLAYER_MOTION record=0x%08X x=%.9f y=%.9f z=%.9f speed=%.9f lap=%u\n",
        record,position[0],position[1],position[2],speed,uint32_t(load(record+844,4)));
}
#endif
static bool observe_race() {
#ifdef CORE_IMPORT_METRICS
    return true;
#else
    return input_script()!=nullptr || telemetry_path();
#endif
}
static bool readable(uint32_t address,uint32_t bytes) {
    return address && !(address&3) && guest_thread->memory->is_committed(address,bytes);
}
static GameplayObservation race_observation(uint32_t controller) {
    GameplayObservation v;
    v.logic_rate=logic_rate();
    v.object=uint32_t(load(0x83E52F8C,4));
    if (!readable(v.object,160) || load(v.object+80,4)!=controller || !readable(controller,2092)) return v;
    // 8224CDC0 installs the GP vtable; 8224E2E0 calls the same 8224B750
    // clock/phase update. GP button 121 supplies mode 1, Time Attack mode 4.
    const auto table=load(controller,4), mode=load(controller+12,4);
    // Live run gp2 (2026-10-30): the first-time Grand Prix story mission uses the Time Attack table with mode 6
    // and object+156 == 1.
    const bool mission=table==0x8219EB78 && mode==6;
    if (!((table==0x8219EB78 && mode==4) || mission || (table==0x8219ECF0 && mode==1)) || load(0x82B0569F,1)!=1 ||
        load(0x83E53810,4)!=0x821AAA50 || load(0x83E53814,4)!=0x3F800000) return v;
    v.controller=controller; v.phase=uint32_t(load(controller+8,4));
    constexpr uint32_t offsets[]={128,132,136,140,148,152,156};
    for (unsigned i=0;i<7;++i) v.config[i]=uint32_t(load(v.object+offsets[i],4));
    if (v.config[6]!=(mission ? 1u : 0u) || load(controller+140,4)!=0) return v;
    if (v.phase>=10 && (load(0x83E53838,4)!=std::bit_cast<uint32_t>(1.0f/logic_rate()) || load(controller+332,4)!=1 ||
        std::bit_cast<double>(load(controller+304,8))!=0)) return v;
    const uint32_t pause=uint32_t(load(controller+2088,4));
    if (pause) {
        if (!readable(pause,124)) return v;
        v.paused=load(pause+123,1)!=0;
    }
    v.elapsed_ms=std::bit_cast<double>(load(controller+88,8));
    v.countdown_ms=std::bit_cast<double>(load(controller+280,8));
    v.supported=true; return v;
}
void race_constructed(uint32_t object) {
    logic_rate_constructed(object);
    if (!observe_race()) return;
    std::lock_guard lock(race_mutex);
    race_progress.constructed(object);
#ifdef CORE_IMPORT_METRICS
    race_object=object;
    analysis_race.store(false);
    race_load_done.store(false);
#endif
}
void race_updated(uint32_t controller) {
    if (!observe_race()) return;
    {   // Achievement menu gate: the race pause owner of any race controller, not only the
        // measured modes. Same fields as race_observation: object+80 == controller, controller+2088 -> byte +123.
        const uint32_t object=uint32_t(load(0x83E52F8C,4));
        bool paused=false;
        if (readable(object,84) && load(object+80,4)==controller && readable(controller,2092)) {
            const uint32_t pause=uint32_t(load(controller+2088,4));
            paused=pause && readable(pause,124) && load(pause+123,1)!=0;
        }
        core::ach_hooks::observe_race_pause(paused);
    }
    const auto value=race_observation(controller);
#ifdef CORE_IMPORT_METRICS
    if (!value.supported) {
        // Once per controller: which contract field rejected it.
        static uint32_t reported=0;
        const uint32_t object=uint32_t(load(0x83E52F8C,4));
        if (reported!=controller && readable(controller,2092) && readable(object,160)) {
            reported=controller;
            core::diagnostic_log("RACE_UNSUPPORTED controller=0x%08X object=0x%08X object_controller=0x%08X vtable=0x%08X mode=%u "
                "phase=%u flag=%u clock=0x%08X/0x%08X cfg6=%u c140=%u c332=%u scale=0x%08X\n",controller,object,
                uint32_t(load(object+80,4)),uint32_t(load(controller,4)),uint32_t(load(controller+12,4)),uint32_t(load(controller+8,4)),
                uint32_t(load(0x82B0569F,1)),uint32_t(load(0x83E53810,4)),uint32_t(load(0x83E53814,4)),uint32_t(load(object+156,4)),
                uint32_t(load(controller+140,4)),uint32_t(load(controller+332,4)),uint32_t(load(0x83E53838,4)));
        }
    }
#endif
    std::unique_lock lock(race_mutex);
    race_progress.observe(value);
    const auto p=race_progress.snapshot(value.object);
    if (p.state==GameplayState::advancing && p.phase==11 && p.countdown_tick==300*p.logic_rate) input_race_begin();
#ifdef CORE_IMPORT_METRICS
    const bool running=p.state==GameplayState::advancing && p.stage==GameplayStage::racing;
    const bool was_running=analysis_race.exchange(running);
    static auto reported=clock_start;
    static uint32_t last_phase=~0u;
    const auto now=std::chrono::steady_clock::now();
    if (running!=was_running)
        core::diagnostic_log("RACE_WINDOW boundary=%s run=%llu tick=%u game_ms=%.9f wall_s=%.9f reason=%s\n",
            running ? "begin" : "end",p.run,p.race_tick,p.elapsed_ms,
            std::chrono::duration<double>(now-clock_start).count(),p.reason);
    if (running!=was_running || last_phase!=p.phase || now-reported>=std::chrono::seconds(1)) {
        core::diagnostic_log("RACE_SAMPLE run=%llu object=0x%08X controller=0x%08X state=%s reason=%s phase=%u countdown_tick=%u race_tick=%u game_ms=%.9f countdown_ms=%.9f config=%u:%u:%u:%u:%u:%u:%u\n",
            p.run,p.object,p.controller,gameplay_state_name(p.state),p.reason,p.phase,p.countdown_tick,p.race_tick,
            p.elapsed_ms,p.countdown_ms,p.config[0],p.config[1],p.config[2],p.config[3],p.config[4],p.config[5],p.config[6]);
        if (running) observe_player_progress(p);
        reported=now; last_phase=p.phase;
    }
#endif
    lock.unlock();
    flush_periodic_diagnostics();
}
void race_step_completed() {
    if (!telemetry_path()) return;
    if (!readable(0x83E52F8C,4)) return;
    const uint32_t object=uint32_t(load(0x83E52F8C,4));
    std::lock_guard lock(race_mutex);
    const auto p=race_progress.snapshot(object);
    if (p.run && p.object==object) observe_logic_telemetry(p);
}
#ifdef CORE_IMPORT_METRICS
bool race_measurement_mode() {
    static const bool enabled=[] {
        const char* value=std::getenv("CORE_RACE_MODE");
        if (!value || std::string_view(value)=="0") return false;
        if (std::string_view(value)!="1") throw std::runtime_error("invalid CORE_RACE_MODE");
        return true;
    }();
    return enabled;
}
GameplayProgress race_snapshot() { std::lock_guard lock(race_mutex); return race_progress.snapshot(race_object); }
void check_race_lifetime() {
    if (!analysis_race.load()) return;
    std::lock_guard lock(race_mutex);
    const auto p=race_progress.snapshot(race_object);
    const auto live=race_observation(p.controller);
    if (load(0x83E52F8C,4)!=race_object || !readable(race_object,84) ||
        load(race_object+80,4)!=p.controller || !live.supported || live.paused || live.phase!=11) {
        analysis_race.store(false);
        core::diagnostic_log("RACE_WINDOW boundary=end reason=object-not-live\n");
    }
}
#endif
static void observe_menu(uint32_t object) {
    if (!input_script() || object<36 || !readable(object-36,504)) return;
    const uint32_t manager=object-36;
    const uint32_t first=uint32_t(load(manager+80,4)), end=uint32_t(load(manager+84,4));
    uint32_t page=0;
    // Read the same active P1 page as 82457348 without a guest callback.
    if (end>=first && end-first<=256*8 && (end-first)%8==0 && (first==end || readable(first,end-first))) {
        for (uint32_t slot=first;slot<end;slot+=8) {
            const uint32_t candidate=uint32_t(load(slot,4));
            if (readable(candidate,348) && load(candidate+344,4)==6 && !(load(candidate+320,4)&16)) { page=candidate; break; }
        }
    }
    if (page) input_menu_page();
#ifdef CORE_IMPORT_METRICS
    const std::array<uint32_t,5> current{object,uint32_t(load(object+4,4)),uint32_t(load(manager+488,4)),
        uint32_t(load(manager+500,4)),page};
    static std::mutex mutex;
    static std::array<uint32_t,5> previous{};
    std::lock_guard lock(mutex);
    if (current==previous) return;
    previous=current;
    core::diagnostic_log("MENU_STATE object=0x%08X state=%u action=%u command=%u page=0x%08X page_vtable=0x%08X\n",
        object,current[1],current[2],current[3],page,page ? uint32_t(load(page,4)) : 0);
#endif
}
uint64_t time_base() {
    const uint64_t ns=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-clock_start).count();
    return (ns/1000000000)*49875000+(ns%1000000000)*49875000/1000000000;
}
void store_vector_left(uint32_t address, const PPCVRegister& value) {
    for (unsigned i=0;i<16-(address&15);++i) store(address+i,value.u8[15-i],1);
}
void store_vector_right(uint32_t address, const PPCVRegister& value) {
    for (unsigned i=0;i<(address&15);++i) store(address-i-1,value.u8[i],1);
}
// Ported from upstream vector_compare_bounds.cpp / vector_unpack.h (GPL-3.0).
PPCVRegister compare_bounds(const PPCVRegister& value, const PPCVRegister& bound) {
    PPCVRegister result{};
    for (unsigned i=0;i<4;++i)
        result.u32[i]=(!(value.f32[i]<=bound.f32[i]) ? 0x80000000u : 0) |
                      (!(value.f32[i]>=-bound.f32[i]) ? 0x40000000u : 0);
    return result;
}
static float half_float(uint16_t half) {
    const uint32_t sign=uint32_t(half&0x8000)<<16;
    uint32_t exponent=(half>>10)&31, mantissa=half&1023, bits=sign;
    if (exponent==31) bits|=0x7F800000|(mantissa<<13);
    else if (exponent) bits|=((exponent+112)<<23)|(mantissa<<13);
    else if (mantissa) {
        exponent=113;
        while (!(mantissa&1024)) { mantissa<<=1; --exponent; }
        bits|=(exponent<<23)|((mantissa&1023)<<13);
    }
    return std::bit_cast<float>(bits);
}
PPCVRegister unpack_half(const PPCVRegister& source, unsigned halves) {
    PPCVRegister result{};
    if (halves==4) for (unsigned i=0;i<4;++i) result.f32[i]=half_float(source.u16[i]);
    else { result.f32[3]=half_float(source.u16[1]); result.f32[2]=half_float(source.u16[0]); result.f32[0]=1; }
    return result;
}
void initialize_context(PPCContext& ctx) {
    ctx.fpscr.csr=ctx.fpscr.getcsr()|0x1F80;
    ctx.fpscr.setcsr(ctx.fpscr.csr);
}
void initialize_functions() {
    functions.resize((PPC_CODE_SIZE + 3) / 4);
    for (auto* entry = PPCFuncMappings; entry->host; ++entry) {
        if (entry->guest < PPC_CODE_BASE || entry->guest - PPC_CODE_BASE >= PPC_CODE_SIZE || entry->guest % 4)
            throw std::runtime_error("function mapping outside code range");
        functions[(entry->guest - PPC_CODE_BASE) / 4] = entry->host;
    }
}
bool valid_function(uint32_t address) {
    return address%4==0 && address>=PPC_CODE_BASE && uint64_t(address)-PPC_CODE_BASE<PPC_CODE_SIZE &&
        functions[(address-PPC_CODE_BASE)/4];
}
// Query-only XEX page metadata, ported from upstream image_protection.cpp (GPL-3.0).
void initialize_image_protection(uint32_t header, uint32_t header_size, uint32_t image_base, uint32_t image_size) {
    auto& memory=*guest_thread->memory;
    const auto invalid=[] { throw std::runtime_error("invalid XEX page descriptors"); };
    if (header_size<24 || !memory.is_committed(header,header_size) || image_base<0x80000000 ||
        image_base%0x10000 || !image_size || image_size%0x10000 || uint64_t(image_base)+image_size>0x90000000) invalid();
    const auto read=[&](uint64_t offset) {
        if (offset>header_size || header_size-offset<4) invalid();
        return uint32_t(load(header+uint32_t(offset),4));
    };
    if (read(0)!=0x58455832 || read(8)!=header_size) invalid();
    const uint64_t security=read(16), optional=read(20);
    if (optional>256 || security%4 || security<24+optional*8 || security>header_size || header_size-security<0x184) invalid();
    const uint64_t size=read(security), count=read(security+0x180);
    if (!count || count>image_size/0x10000 || size!=0x184+count*24 || size>header_size-security ||
        read(security+4)!=image_size || read(security+0x110)!=image_base) invalid();
    struct Region { uint32_t address, length, protect; };
    std::vector<Region> regions;
    uint64_t cursor=image_base;
    for (uint64_t i=0;i<count;++i) {
        const auto word=read(security+0x184+i*24), type=word&15, pages=word>>4;
        const uint64_t end=cursor+uint64_t(pages)*0x10000;
        if (!pages || (type!=1 && type!=2 && type!=3) || end>uint64_t(image_base)+image_size) invalid();
        regions.push_back({uint32_t(cursor),uint32_t(end-cursor),type==2 ? 4u : 2u}); cursor=end;
    }
    if (cursor!=uint64_t(image_base)+image_size) invalid();
    for (const auto& region:regions) memory.set_protection(region.address,region.length,region.protect);
}
void call_indirect(PPCContext& ctx, uint8_t* base, uint32_t address) {
    if (!valid_function(address)) {
        core::diagnostic_log("BOOT stop=unmapped-indirect target=0x%08X pc=0x%08X last_import=%s\n",address,guest_thread->pc,guest_thread->last_import);
        throw std::runtime_error("unmapped indirect guest target");
    }
    const uint32_t title=address==0x8244F880 ? ctx.r3.u32 : 0;
    const uint32_t menu=address==0x824578F0 ? ctx.r3.u32 : 0;
#ifdef CORE_IMPORT_METRICS
    // Observe the actual RenderNextFrame body, once across forwarding thunks.
    const uint32_t movie=address==0x82827930 ? ctx.r3.u32 : 0;
    const uint32_t movie_flags=ctx.r4.u32;

#endif
    functions[(address - PPC_CODE_BASE) / 4](ctx, base);
    if (title && input_script() && load(title+4,4)==10) input_menu_ready();
    if (menu) observe_menu(menu);
#ifdef CORE_IMPORT_METRICS
    // Observe the original title update after it returns; never change its state.
    if (title) {
        const uint64_t current=(load(title+4,4)<<32)|title;
        const auto previous=analysis_title.exchange(current,std::memory_order_relaxed);
        // Title-owned dialogs precede the menu manager observed below.
        if (input_script() && current!=previous) {
            const auto state=uint32_t(current>>32);
            core::diagnostic_log("TITLE_STATE object=0x%08X state=%u page=%s tutorial_skip=%u\n",
                title,state,state==20 ? "omochao-tutorial" : "title",state==20 ? uint32_t(load(title+224,1)) : 0);
        }
    }
    if (movie) {
        struct Progress { uint64_t calls=0, successes=0; uint32_t status=~0u; std::chrono::steady_clock::time_point reported{}; };
        static std::mutex lock;
        static std::unordered_map<uint32_t,Progress> players;
        std::lock_guard guard(lock);
        auto& progress=players[movie];
        ++progress.calls;
        const auto now=std::chrono::steady_clock::now();
        if (progress.calls==1) core::diagnostic_log("MOVIE_START player=0x%08X wall_s=%.9f\n",movie,
            std::chrono::duration<double>(now-clock_start).count());
        if (ctx.r3.u32==0) ++progress.successes;
        if (progress.status!=ctx.r3.u32 || now-progress.reported>=std::chrono::seconds(2)) {
            progress.reported=now; progress.status=ctx.r3.u32;
            const uint32_t table=uint32_t(load(movie,4));
            core::diagnostic_log("MOVIE player=0x%08X target=0x%08X flags=0x%X calls=%llu status=0x%08X timestamp_ms=%llu active=%u state_fn=0x%08X flags_fn=0x%08X stop_fn=0x%08X clock_fn=0x%08X wall_s=%.9f render_successes=%llu\n",
                movie,address,movie_flags,static_cast<unsigned long long>(progress.calls),ctx.r3.u32,
                static_cast<unsigned long long>(load(movie+288,8)),uint32_t(load(movie+240,4)),uint32_t(load(table+248,4)),
                uint32_t(load(table+252,4)),uint32_t(load(table+260,4)),uint32_t(load(table+124,4)),
                std::chrono::duration<double>(now-clock_start).count(),progress.successes);
        }
    }
#endif
}
[[noreturn]] void unsupported(uint32_t pc, const char* instruction) {
    guest_thread->pc=pc;
    core::diagnostic_log("BOOT stop=unsupported-instruction pc=0x%08X instruction=%s last_import=%s\n",pc,instruction,guest_thread->last_import);
    throw std::runtime_error("unsupported guest instruction");
}
uint64_t load(uint32_t address, unsigned width) {
    uint8_t bytes[8];
    guest_thread->memory->read(address, bytes, width);
    uint64_t result = 0;
    for (unsigned i = 0; i < width; ++i) result = (result << 8) | bytes[i];
    return result;
}
void store(uint32_t address, uint64_t value, unsigned width) {
    uint8_t bytes[8];
    for (unsigned i = 0; i < width; ++i) bytes[i] = uint8_t(value >> ((width - 1 - i) * 8));
    guest_thread->memory->write(address, bytes, width);
}
void zero(uint32_t address, unsigned length) {
    const uint8_t bytes[128]{};
    if (length > sizeof(bytes)) throw std::invalid_argument("invalid cache zero length");
    guest_thread->memory->write(address, bytes, length);
}
uint64_t load_reserved(uint32_t address, unsigned width) {
    return guest_thread->memory->load_reserved(address, width, guest_thread->reservation);
}
bool store_conditional(uint32_t address, uint64_t value, unsigned width) {
    return guest_thread->memory->store_conditional(address, value, width, guest_thread->reservation);
}
}
