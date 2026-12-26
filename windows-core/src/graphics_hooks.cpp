// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
// Adapted from Free-Riders-Recompiled fcf9b77, guest_graphics_hooks.cpp (GPL-3.0).
#include "runtime.h"
#include "guest_device.h"
#include "live/menu_camera.h"
#include "live/gfx_options.h"
#include <array>
#include <atomic>
#include <cmath>
#include <stdexcept>
#include <bit>
#include <cstdio>
#include <cstdlib>
#ifdef CORE_IMPORT_METRICS
#include "race_observer.h"
namespace core { extern std::atomic<uint64_t> analysis_title; }
#endif

static core::GuestDevice& device() {
    if (!guest_thread->device) throw std::runtime_error("graphics device service is unavailable");
    return *guest_thread->device;
}
static void site(uint32_t pc,uint32_t lr) {
    device().capture_site(pc,lr);
}
#if CORE_CAPTURE_MODE || CORE_LIVE_COMMANDS
core::capture::Call core::capture_enter(uint32_t pc,uint32_t lr,std::array<uint64_t,8> args) {
    return device().capture_enter(pc,lr,args);
}
void core::capture_leave(const capture::Call& call,uint32_t result) { device().capture_leave(call,result); }
void core::capture_constants(uint32_t device_address) {
#if CORE_CAPTURE_MODE
    if(!device().renders())device().capture().constants(device_address);
#endif
}
void core::capture_resolve(std::array<uint32_t,8> args,uint64_t depth,uint32_t stack) {
    if(device().renders()) {
        auto& memory=*guest_thread->memory;
        if(uint64_t(stack)+104>GuestMemory::size || !memory.is_committed(stack+92,12))throw std::runtime_error("invalid live Resolve stack operands");
        device().live_resolve(args,depth,uint32_t(core::load(stack+92,4)),uint32_t(core::load(stack+100,4)));return;
    }
    auto& memory=*guest_thread->memory;
    if(uint64_t(stack)+104>GuestMemory::size || !memory.is_committed(stack+92,12)) {
#if CORE_CAPTURE_MODE == 3
        throw std::runtime_error("invalid Resolve entry stack operands");
#else
#if CORE_CAPTURE_MODE
        device().capture().failure();
#endif
        return;
#endif
    }
#if CORE_CAPTURE_MODE
    device().capture().resolve(args[0],args,depth,uint32_t(core::load(stack+92,4)),uint32_t(core::load(stack+100,4)));
#endif
}
#endif
void core::shader_created(uint32_t object) { device().shader_created(object); }
void core::texture_created(int32_t status, uint32_t output) {
    if (status<0) return;
    if (!output || output%4 || !guest_thread->memory->is_committed(output,4))
        throw std::runtime_error("invalid texture creation output");
    device().texture_created(uint32_t(core::load(output,4)));
}
// CPU-only NullBackend equivalent of upstream resource_coherency.cpp (GPL-3.0).
void core::resource_coherency(uint32_t resource, uint32_t address, uint32_t size) {
    auto& memory=*guest_thread->memory;
    if (!device().created() || guest_thread->reservation.valid || !resource || resource%4 ||
        !memory.is_committed(resource,24) || !memory.owns_physical(address,size)) {
        guest_thread->pc=0x824F1D88;
        core::diagnostic_log("GRAPHICS invalid-coherency resource=0x%08X address=0x%08X bytes=%u\n",resource,address,size);
        throw std::runtime_error("invalid CPU-only resource coherency request");
    }
    std::atomic_thread_fence(std::memory_order_acq_rel);
    device().capture_lock(resource,address,size);
}
static void defaults(PPCContext& ctx, uint8_t* base) {
    const uint64_t lr=ctx.lr;
    ctx.r3.u64=core::GuestDevice::address;
    try { sub_82500B38(ctx,base); }
    catch (...) { ctx.lr=lr; throw; }
    ctx.lr=lr;
    ctx.r3.u64=0;
}
PPC_FUNC(sub_824F4CF0) {
    guest_thread->pc=0x824F4CF0;
    device().create(ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32,ctx.r8.u32);
    defaults(ctx,base);
    core::diagnostic_log("GRAPHICS created device=0x%08X width=%u height=720 backend=%s\n",core::GuestDevice::address,
        unsigned(core::load(core::GuestDevice::address+0x35BC,4)),device().renders()?"live":"null");
}
// W1 widescreen (semantics from upstream game_patches.cpp sub_8249B068, re-implemented). The graphics object
// initializer copies the presentation parameters it is given (word 0 = width) into its record at +192 and derives
// the 2D screen size and views from them, then creates the device from that record. A wide logical width is written
// into the parameters first so the record, the device and the native surface agree. The 3D cameras copy their
// default aspect from 0x82B34BE0 (16/9, with aspect/2 at +4) when constructed: it becomes W/720 (hor+). Data only.
PPC_FUNC(core_original_sub_8249B068);
PPC_FUNC(sub_8249B068) {
    const uint32_t wide=device().logical_width();
    if (wide>1280) {
        const uint32_t parameters=ctx.r3.u32;
        if (parameters && !(parameters&3) && guest_thread->memory->is_committed(parameters,4) && core::load(parameters,4)==1280)
            core::store(parameters,wide,4);
        constexpr uint32_t aspect_address=0x82B34BE0;
        const float before=std::bit_cast<float>(uint32_t(core::load(aspect_address,4)));
        const float aspect=float(wide)/720.0f;
        core::store(aspect_address,std::bit_cast<uint32_t>(aspect),4);
        core::store(aspect_address+4,std::bit_cast<uint32_t>(aspect*0.5f),4);
        core::diagnostic_log("GAME_PATCH wide parameters=0x%08X width=%u camera_aspect=%.7f was=%.7f\n",parameters,wide,aspect,before);
    }
    core_original_sub_8249B068(ctx,base);
}
// B3 menu projection (live/menu_camera.h; upstream 49fb08d src/game_patches.cpp:118-177, adapted to this hook layer).
namespace {
namespace mc=core::live::menu_camera;
mc::Mode menu_camera_mode() {
    static const mc::Mode mode=[] {
        const mc::Mode m=mc::env_mode();
        core::diagnostic_log("GAME_PATCH menu_camera mode=%s\n",mc::mode_name(m));
        return m;
    }();
    return mode;
}
struct ViewState { uint32_t logical=0, buffer=0; float x=0, y=0, w=0, h=0; };
bool view_state(ViewState& s) {
    if (!guest_thread->device || !guest_thread->device->created()) return false;
    s.logical=guest_thread->device->logical_width();
    if (s.logical<=1280) return false;
    const uint32_t a=core::GuestDevice::address;
    const auto f=[&](uint32_t offset) { return std::bit_cast<float>(uint32_t(core::load(a+offset,4))); };
    s.buffer=uint32_t(core::load(a+0x35BC,4)); s.x=f(0x3218); s.y=f(0x321C); s.w=f(0x3220); s.h=f(0x3224);
    return true;
}
// k > 1 when the camera at `camera` is wider than 16:9 and the projection is made for a 16:9 screen.
double projection_stretch(uint32_t camera,bool at_pause_site) {
    if (menu_camera_mode()==mc::Mode::off) return 0.0;
    ViewState s;
    if (!view_state(s)) return 0.0;
    const bool racing=core::load(mc::racing_address,4)!=0;
    if (!mc::stretch_applies(racing,mc::menu_view(s.logical,s.buffer,s.x,s.y,s.w,s.h),at_pause_site)) return 0.0;
    if (!camera || (camera&3) || !guest_thread->memory->is_committed(camera+352,64)) return 0.0;
    std::array<std::array<float,2>,3> columns{};
    for (uint32_t row=0;row<3;++row) for (uint32_t column=0;column<2;++column)
        columns[row][column]=std::bit_cast<float>(uint32_t(core::load(camera+352+16*row+4*column,4)));
    return mc::stretch_factor(columns);
}
double layout_centre() {
    const double centre=std::bit_cast<float>(uint32_t(core::load(mc::centre_address,4)));
    return centre>0 && centre<8192 ? centre : 0.0;
}
}
// 8226CB10(out=r3, point=r4): layout x at out+0 = (ndc_x+1)*640 through the title services' current camera
// [[[[83E516A0]+116]+8]+4*[[83E516A0]+116]+28]].
PPC_FUNC(core_original_sub_8226CB10);
PPC_FUNC(sub_8226CB10) {
    const uint32_t out=ctx.r3.u32;
    core_original_sub_8226CB10(ctx,base);
    if (menu_camera_mode()==mc::Mode::off || !guest_thread->device) return;
    auto& memory=*guest_thread->memory;
    const auto word=[&](uint32_t address) { return address && !(address&3) && memory.is_committed(address,4) ? uint32_t(core::load(address,4)) : 0u; };
    const uint32_t services=word(0x83E516A0), table=services?word(services+116):0;
    const uint32_t cameras=table?word(table+8):0, index=table?word(table+28):0;
    const uint32_t camera=cameras && index<4096?word(cameras+4*index):0;
    const double k=projection_stretch(camera,false), centre=layout_centre();
    if (k==0.0 || centre==0.0 || (out&3) || !memory.is_committed(out,4)) return;
    const float x=std::bit_cast<float>(uint32_t(core::load(out,4)));
    if (std::isfinite(x)) core::store(out,std::bit_cast<uint32_t>(mc::stretch(x,centre,k)),4);
}
// 823F18D0(camera=r3, point=r4): returns layout x (high word) and y (low word) in r3.
PPC_FUNC(core_original_sub_823F18D0);
PPC_FUNC(sub_823F18D0) {
    const uint32_t camera=ctx.r3.u32, lr=uint32_t(ctx.lr);
    core_original_sub_823F18D0(ctx,base);
    if (menu_camera_mode()==mc::Mode::off || !guest_thread->device) return;
    const double k=projection_stretch(camera,mc::pause_site(lr)), centre=layout_centre();
    if (k==0.0 || centre==0.0) return;
    const float x=std::bit_cast<float>(uint32_t(ctx.r3.u64>>32));
    if (std::isfinite(x)) ctx.r3.u64=(uint64_t(std::bit_cast<uint32_t>(mc::stretch(x,centre,k)))<<32)|(ctx.r3.u64&0xFFFFFFFFull);
}
// CORE_RADIAL_BLUR=0: vtable 0x821A8A14 +24, called from sub_82447580. A blur with +21 clear already leaves this way,
// returning and writing nothing; the screen capture before it and HeatHaze (sub_82446610) stay.
PPC_FUNC(core_original_sub_82446B80);
PPC_FUNC(sub_82446B80) {
    static const bool enabled=core::live::radial_blur_config();
    if (enabled) core_original_sub_82446B80(ctx,base);
}
// A wide race: 0x82B34BE0 reaches the cameras built from it, but some race cameras (World Grand Prix) arrive with their
// own 16:9 aspect at +492, and the picture is then the 16:9 view stretched. The aspect is set once per frame, in the
// current camera, for the next matrix. CORE_RACE_CAMERA=off leaves them. CORE_WIDE_CAM_PROBE=1 logs what it sees.
static uint32_t current_camera() {
    auto& memory=*guest_thread->memory;
    const auto word=[&](uint32_t address) { return address && !(address&3) && memory.is_committed(address,4) ? uint32_t(core::load(address,4)) : 0u; };
    const uint32_t services=word(0x83E516A0), table=services?word(services+116):0;
    const uint32_t cameras=table?word(table+8):0, index=table?word(table+28):0;
    const uint32_t camera=cameras && index<4096?word(cameras+4*index):0;
    return camera && !(camera&3) && memory.is_committed(camera,620) ? camera : 0;
}
static void wide_race_camera() {
    static const bool enabled=[]{ const char* v=std::getenv("CORE_RACE_CAMERA"); return !v || std::string_view(v)!="off"; }();
    static const bool probe=[]{ const char* v=std::getenv("CORE_WIDE_CAM_PROBE"); return v && *v=='1'; }();
    if (!enabled && !probe) return;
    if (!guest_thread->device || !guest_thread->device->created()) return;
    const uint32_t wide=guest_thread->device->logical_width();
    if (wide<=1280 || !core::load(mc::racing_address,4)) return;
    const uint32_t camera=current_camera();
    if (!camera) return;
    const auto f=[](uint32_t address) { return std::bit_cast<float>(uint32_t(core::load(address,4))); };
    const float aspect=f(camera+492);
    if (probe) {
        static uint32_t n=0;
        if (!(++n%240)) {
            double x=0,y=0;
            for (uint32_t row=0;row<3;++row) { const double u=f(camera+352+16*row),v=f(camera+356+16*row); x+=u*u; y+=v*v; }
            core::diagnostic_log("WIDE_CAM n=%u camera=%08X vtable=%08X aspect=%.4f y_over_x=%.4f\n",n,camera,uint32_t(core::load(camera,4)),aspect,x>0?std::sqrt(y/x):0.0);
        }
    }
    if (enabled && std::fabs(aspect-16.0f/9.0f)<0.001f) {
        static bool logged=false;
        if (!logged) { logged=true; core::diagnostic_log("GAME_PATCH race_camera camera=%08X vtable=%08X aspect=%.4f -> %.4f\n",camera,uint32_t(core::load(camera,4)),aspect,float(wide)/720.0f); }
        core::store(camera+492,std::bit_cast<uint32_t>(float(wide)/720.0f),4);
    }
}
PPC_FUNC(sub_824F4858) {
    guest_thread->pc=0x824F4858;
    device().reset(ctx.r3.u32,ctx.r4.u32);
    defaults(ctx,base);
}
PPC_FUNC(sub_824F6DC8) {
    guest_thread->pc=0x824F6DC8;
    site(0x824F6DC8,uint32_t(ctx.lr));
    device().clear(ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32,ctx.f1.u64,ctx.r9.u32);
}
PPC_FUNC(sub_824F5288) {
    guest_thread->pc=0x824F5288;
    site(0x824F5288,uint32_t(ctx.lr));
    device().classify_draw(ctx.r1.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32);
    device().draw_up(ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32);
}
PPC_FUNC(sub_824F52D0) {
    guest_thread->pc=0x824F52D0;
    site(0x824F52D0,uint32_t(ctx.lr));
    device().classify_draw(ctx.r1.u32);
    device().draw_vertices(ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32);
}
PPC_FUNC(sub_824F56E8) {
    guest_thread->pc=0x824F56E8;
    site(0x824F56E8,uint32_t(ctx.lr));
    device().classify_draw(ctx.r1.u32);
    device().draw_indexed(ctx.r3.u32,ctx.r4.u32,ctx.r5.s32,ctx.r6.u32,ctx.r7.u32);
}

PPC_FUNC(sub_824F8AD8) {
    guest_thread->pc=0x824F8AD8;
    site(0x824F8AD8,uint32_t(ctx.lr));
    device().insert_callback(ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32);
}
PPC_FUNC(sub_824F8720) {
    guest_thread->pc=0x824F8720;
    ctx.r3.u64=device().discard_commands(ctx.r3.u32);
}
PPC_FUNC(sub_824E65A0) {
    guest_thread->pc=0x824E65A0;
    site(0x824E65A0,uint32_t(ctx.lr));
#ifdef CORE_IMPORT_METRICS
    core::check_race_lifetime();
#endif
    wide_race_camera();
    device().present(ctx.r3.u32);
    // Complete the detached frame batch; callbacks queued by a callback belong to the next frame.
    for (const auto& [routine,argument]:device().take_callbacks()) {
        const PPCContext saved=ctx;
        ctx.r3.u64=argument;
        try { core::call_indirect(ctx,base,routine); }
        catch (...) { ctx=saved; throw; }
        ctx=saved;
    }
#ifdef CORE_FUNC_CENSUS
    core::census::present();
#endif
#ifdef CORE_IMPORT_METRICS
    static const unsigned seconds=[] {
        const char* value=std::getenv("CORE_RUN_SECONDS");
        if (!value) return 0u;
        char* end=nullptr; const auto result=std::strtoul(value,&end,10);
        if (!*value || *end || result>3600) throw std::runtime_error("invalid CORE_RUN_SECONDS");
        return unsigned(result);
    }();
    static const unsigned race_ticks=[] {
        const char* value=std::getenv("CORE_RACE_TICKS");
        if (!value) return 0u;
        char* end=nullptr; const auto result=std::strtoul(value,&end,10);
        if (!*value || *end || result>216000) throw std::runtime_error("invalid CORE_RACE_TICKS");
        if (result && !core::race_measurement_mode()) throw std::runtime_error("CORE_RACE_TICKS requires CORE_RACE_MODE=1");
        return unsigned(result);
    }();
    static const auto start=std::chrono::steady_clock::now();
    static auto next=start;
    static std::chrono::steady_clock::time_point title_start{};
    static uint64_t frames=0;
    const auto now=std::chrono::steady_clock::now();
    const auto title=core::analysis_title.load(std::memory_order_relaxed);
    const bool race_mode=core::race_measurement_mode();
    const auto race=race_mode ? core::race_snapshot() : core::GameplayProgress{};
    const bool active=race_mode ? core::analysis_race.load() : (title>>32)==10;
    static bool race_started=false;
    static double race_start_ms=0;
    static uint32_t race_start_tick=0;
    // Telemetry samples the final world update at the next completed-step boundary.
    if (race_mode && !active && race_started && !core::race_telemetry_enabled()) throw std::runtime_error("race-window-interrupted");
    if (race_mode && !active && !race_started && now-start>=std::chrono::minutes(10)) throw std::runtime_error("race-bootstrap-timeout");
    if (active) {
        if (race_mode && !race_started) { race_started=true; race_start_ms=race.elapsed_ms; race_start_tick=race.race_tick; }
        if (title_start==std::chrono::steady_clock::time_point{}) title_start=now;
    } else title_start={};
    ++frames;
    if (now>=next) {
        core::diagnostic_log("CLOCK_SAMPLE frames=%llu wall_s=%.6f forced=0x%08X milliseconds=0x%08X seconds=0x%08X frames_delta=0x%08X updates=%u clock_frames=%u title=0x%08X title_state=%u title_s=%.6f\n",
            frames,std::chrono::duration<double>(now-start).count(),unsigned(core::load(0x83E53814,4)),
            unsigned(core::load(0x83E53830,4)),unsigned(core::load(0x83E53834,4)),
            unsigned(core::load(0x83E53838,4)),unsigned(core::load(0x83E5385C,4)),
            unsigned(core::load(0x83E53848,4)),uint32_t(title),uint32_t(title>>32),
            title_start==std::chrono::steady_clock::time_point{} ? 0 : std::chrono::duration<double>(now-title_start).count());
        next=now+std::chrono::seconds(1);
    }
    core::flush_periodic_diagnostics();
    const bool soak=seconds && title_start!=std::chrono::steady_clock::time_point{} && now-title_start>=std::chrono::seconds(seconds) &&
        (!race_mode || race.elapsed_ms-race_start_ms>=seconds*1000.0);
    const bool interval=race_mode && race_started && race_ticks && race.race_tick-race_start_tick>=race_ticks;
    if (soak || interval) {
        if (race_mode) core::diagnostic_log("RACE_COMPLETE run=%llu wall_s=%.9f game_s=%.9f race_tick=%u\n",race.run,
            std::chrono::duration<double>(now-title_start).count(),(race.elapsed_ms-race_start_ms)/1000,race.race_tick);
        throw std::runtime_error("measurement-complete");
    }
#endif
}
