// SPDX-License-Identifier: GPL-3.0-or-later
#include "dpi.h"
#include "device.h"
#include "aspect.h"
#include "tap.h"
#include "clear_diagnostics.h"
#include "state.h"
#include "l4.h"
#include "interp.h"
#include "race_skip.h"
#include "smooth_load.h"
#include "gfx_options.h"
#include "../graphics_backend.h"
#include "../logic_rate.h"
#include "../host_scheduler.h"
#include "../diagnostics.h"
#include "../race_observer.h"
#include "../settings.h"
#include "../input_bindings.h"
#include <array>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <set>
#include <string_view>
#include <thread>

namespace core {
namespace {
static std::string_view env(const char* name, std::string_view fallback = {}) {
    const char* value = std::getenv(name); return value ? value : fallback;
}
// Player settings: settings.ini next to the executable ("key=value", '#' or ';' comments), same idea as the upstream
// launcher's file. The environment variable wins so scripts and measurements stay deterministic.
using Dump=live::FrameSelection;
void stage_log(FILE* file,const live::Timing::Stages* stages=nullptr) {
    using S=live::Timing::Stages;
    static constexpr std::pair<const char*,uint64_t S::*> columns[]={
        {"draws_attempted",&S::attempted},{"draws_native",&S::native},{"draws_shaders_ready",&S::shaders_ready},
        {"draws_viewport",&S::viewport},{"draws_scissor",&S::scissor},{"draws_pso_ready",&S::pso_ready},{"draws_color_write",&S::color_write},
        {"draws_depth_enabled",&S::depth_enabled},{"draws_blend_enabled",&S::blend_enabled},{"draws_alpha_enabled",&S::alpha_enabled},
        {"draws_shader_pending",&S::shader_pending},{"draws_pso_pending",&S::pso_pending},{"draws_pso_failed",&S::pso_failed},
        {"draws_vs_pass",&S::vs_pass},{"draws_clip_pass",&S::clip_pass},{"draws_raster_pass",&S::raster_pass},
        {"draws_samples_pass",&S::samples_pass},{"draws_gpu_unmeasured",&S::gpu_unmeasured}};
    for(auto [name,field]:columns)if(stages)std::fprintf(file,",%llu",stages->*field);else std::fprintf(file,",%s",name);
}
using TextureStats=live::Timing::Textures;
static constexpr std::pair<const char*,uint64_t TextureStats::*> texture_columns[]={
    {"texture_uploads",&TextureStats::uploads},{"texture_cache_hits",&TextureStats::cache_hits},
    {"texture_invalidations",&TextureStats::invalidations},{"texture_read_bytes",&TextureStats::read_bytes},
    {"texture_read_races",&TextureStats::read_races},{"texture_read_failures",&TextureStats::read_failures},
    {"unknown_texture_formats",&TextureStats::unknown_formats},{"unsupported_texture_dimensions",&TextureStats::unsupported_dimensions},
    {"texture_mip_fallbacks",&TextureStats::mip_fallbacks},{"texture_locked_reads",&TextureStats::locked_reads},
    {"sampler_fallbacks",&TextureStats::sampler_fallbacks},{"movie_texture_refreshes",&TextureStats::movie_refreshes},
    {"texture_white_substitutions",&TextureStats::white_substitutions},{"texture_base_mip_binds",&TextureStats::base_mip_binds}};
void texture_log(FILE* file,const TextureStats* stats=nullptr) {
    for(auto [name,field]:texture_columns)if(stats)std::fprintf(file,",%llu",stats->*field);else std::fprintf(file,",%s",name);
}
using TargetStats=live::Timing::Targets;
static constexpr std::pair<const char*,uint64_t TargetStats::*> target_columns[]={
    {"rt_cache_hits",&TargetStats::cache_hits},{"rt_created",&TargetStats::created},{"rt_alias_binds",&TargetStats::alias_binds},
    {"edram_reinterpret_copies",&TargetStats::reinterpret_copies},{"target_clears",&TargetStats::clears},
    {"unsupported_surfaces",&TargetStats::unsupported_surfaces},
    {"resolve_copies",&TargetStats::resolve_copies},{"resolve_blits",&TargetStats::resolve_blits},
    {"unknown_resolve_recipes",&TargetStats::unknown_resolve_recipes},{"readback_locks",&TargetStats::readback_locks},
    {"requested_samples_1",&TargetStats::requested_samples_1},{"requested_samples_2",&TargetStats::requested_samples_2},
    {"requested_samples_4",&TargetStats::requested_samples_4},{"unknown_sample_words",&TargetStats::unknown_sample_words},
    {"readiness_waits",&TargetStats::readiness_waits},{"descriptor_table_binds",&TargetStats::table_binds},
    {"srv_descriptor_writes",&TargetStats::srv_writes},{"sampler_descriptor_writes",&TargetStats::sampler_writes},
    {"texture_binding_hits",&TargetStats::binding_hits},{"raw_resource_barriers",&TargetStats::barriers},
    {"resolve_texture_binds",&TargetStats::resolve_texture_binds},{"guest_texture_binds",&TargetStats::guest_texture_binds},
    {"resolve_guest_binds",&TargetStats::resolve_guest_binds},{"resolve_destinations_never_bound",&TargetStats::resolve_never_bound},
    {"resolve_destinations_pending",&TargetStats::resolve_pending}};
void target_log(FILE* file,const TargetStats* stats=nullptr) {
    for(auto [name,field]:target_columns)if(stats)std::fprintf(file,",%llu",stats->*field);else std::fprintf(file,",%s",name);
    if(stats)std::fprintf(file,",%.6f,%.6f,%.6f",stats->readback_wait_ms,stats->readiness_wait_ms,stats->texture_bind_ms);
    else std::fprintf(file,",readback_wait_ms,readiness_wait_ms,texture_bind_ms");
}
using Performance=live::Timing::Performance;
static constexpr std::pair<const char*,uint64_t Performance::*> performance_columns[]={
    {"invalidate_calls",&Performance::invalidate_calls},{"invalidate_candidates",&Performance::invalidate_candidates},
    {"invalidate_skips",&Performance::invalidate_skips},{"binding_misses",&Performance::binding_misses},
    {"index_uploads",&Performance::index_uploads},{"input_bytes",&Performance::input_bytes},
    {"release_resolved_visits",&Performance::release_resolved_visits},{"release_target_visits",&Performance::release_target_visits},
    {"binding_fallback_mismatches",&Performance::binding_fallback_mismatches}};
void phase_log(FILE* file,const live::Timing* timing=nullptr) {
    for(size_t i=0;i<live::phase_names.size();++i)if(timing)std::fprintf(file,",%.6f",timing->phases_ms[i]);else std::fprintf(file,",ph_%s_ms",live::phase_names[i]);
    if(timing)std::fprintf(file,",%.6f",timing->ph_other_ms);else std::fprintf(file,",ph_other_ms");
    for(auto [name,field]:performance_columns)if(timing)std::fprintf(file,",%llu",timing->performance.*field);else std::fprintf(file,",%s",name);
}
using Compilation=live::Timing::Compilation;
static constexpr std::pair<const char*,uint64_t Compilation::*> compilation_columns[]={
    {"pso_precompiled",&Compilation::pso_precompiled},{"pso_library_hits",&Compilation::pso_library_hits},
    {"pso_library_misses",&Compilation::pso_library_misses},{"pso_unlisted",&Compilation::pso_unlisted},
    {"pso_budget_skips",&Compilation::pso_budget_skips},{"blits_skipped_not_ready",&Compilation::blits_skipped_not_ready},
    {"manifest_shader_missing",&Compilation::manifest_shader_missing}};
void compilation_log(FILE* file,const live::Timing* t=nullptr) {
    if(!t)std::fprintf(file,",pso_precompiled,pso_library_hits,pso_library_misses,pso_compile_ms,pso_unlisted,pso_budget_skips,blits_skipped_not_ready,manifest_shader_missing,boot_ms,endframe_wait_for_frame,pso_library_load_ms,pso_boot_parallelism");
    else {const auto& c=t->compilation;std::fprintf(file,",%llu,%llu,%llu,%.6f,%llu,%llu,%llu,%llu,%.6f,%llu,%.6f,%llu",
        c.pso_precompiled,c.pso_library_hits,c.pso_library_misses,c.pso_compile_ms,c.pso_unlisted,c.pso_budget_skips,c.blits_skipped_not_ready,c.manifest_shader_missing,c.boot_ms,t->frame>=2?t->frame-1:0,c.pso_library_load_ms,c.pso_boot_parallelism);}
}
void recording_log(FILE* file,const live::Recording* r=nullptr) {
    for(auto [name,field]:live::recording_columns)if(r)std::fprintf(file,",%llu",r->*field);else std::fprintf(file,",%s",name);
    for(size_t i=0;i<live::rec_phase_names.size();++i)if(r)std::fprintf(file,",%.6f",r->phases_ms[i]);else std::fprintf(file,",rec_ph_%s_ms",live::rec_phase_names[i]);
    if(r)std::fprintf(file,",%.6f",r->rec_ph_other_ms);else std::fprintf(file,",rec_ph_other_ms");
}
void texture_work_log(FILE* file,const live::TextureWork* t=nullptr) {
    for(auto [name,field]:live::texture_work_counts)if(t)std::fprintf(file,",%llu",t->*field);else std::fprintf(file,",%s",name);
    for(auto [name,field]:live::texture_work_phases)if(t)std::fprintf(file,",%.6f",t->*field);else std::fprintf(file,",%s",name);
}
void tail1_log(FILE* file,const live::Recording* r=nullptr) {
    for(auto [name,field]:live::tail1_columns)if(r)std::fprintf(file,",%llu",r->*field);else std::fprintf(file,",%s",name);
}
void tex1_log(FILE* file,const live::Tex1Work* t=nullptr) {
    if(t)std::fprintf(file,",%.6f,%llu,%llu",t->ph_tex_parallel_ms,t->tex_parallel_jobs,t->tex_early_jobs);
    else std::fprintf(file,",ph_tex_parallel_ms,tex_parallel_jobs,tex_early_jobs");
}
class LiveBackend final : public NullBackend {
    struct ReadbackRequest {uint32_t address,length;std::promise<void> completed;};
    std::mutex gpu_ranges_mutex_;
    std::set<std::pair<uint32_t,uint32_t>> gpu_ranges_;
    live::Options options_;
    Dump dump_{env("CORE_FRAME_DUMP")};
    live::Queue queue_;
    const uint32_t pso1_=live::pso1_config();
    const bool loadhook_=live::loadhook_config();
    const bool loadgate_solo_=live::loadgate_solo_config(); // B1: validated at startup like CORE_LIVE_LOADHOOK
    std::atomic<bool> pso_active_{false};
    std::mutex phase_mutex_;
    live::PsoPhaseState pso_phase_;
    std::atomic<uint64_t> phase_epoch_{0};
    uint64_t gated_epoch_=UINT64_MAX,observed_epoch_=0;
    live::PsoLoadGate loadgate_;
    uint32_t loadgate_phase_id_=0;
    std::mutex loadgate_snapshot_mutex_;
    live::LoadGateSnapshot loadgate_snapshot_;
    std::atomic<bool> loadgate_observing_{false};
    std::atomic<uint64_t> loadgate_revision_{0};
    uint64_t observed_loadgate_revision_=0;
    bool last_racing_=false; // The graphics producer owns the fast-path observation.
    std::atomic<bool> frame_racing_{false},frame_running_{false},frame_paused_{false}; // S5B-P3: race word and race proper at the last guest Present
    uint8_t photo_flags_=0; // graphics producer; copied into the ordered batch / end-frame flags
    void log_loadgate(live::LoadGateResult result,const char* reason) {
        using R=live::LoadGateResult;
        const auto* name=result==R::ready?"ready":result==R::timeout?"timeout":result==R::failed?"failed":"bypass";
        const auto phase=live::pso_phase_name(loadgate_phase_id_);
#ifdef CORE_IMPORT_METRICS
        race_load_done.store(true);
#endif
        core::diagnostic_log("PSO_LOADGATE phase=%s frames_held=%llu waited_ms=%.6f result=%s epoch=%llu generation=%llu reason=%s\n",
            phase.c_str(),loadgate_.frames_held,loadgate_.waited_ms,name,loadgate_.epoch,loadgate_.generation,reason);
        const auto status=loadgate_.snapshot.status;
        core::diagnostic_log("PSO_GATE phase=%s waited_ms=%.6f pending=%zu failed=%zu result=%s source=loadhook\n",
            phase.c_str(),loadgate_.waited_ms,status.pending,status.failed,
            result==R::timeout?"TIMEOUT_CONTINUE_SKIP":result==R::failed?"FAILED_CONTINUE_SKIP":name);
        if(result==R::timeout)core::diagnostic_log("PSO_LOADGATE TIMEOUT_CONTINUE_SKIP: 120 s deadline reached; releasing guest loading\n");
        if(loadgate_.released || loadgate_.started)
            queue_.push({live::Op::pso_loadgate_end,0,0,0,0,0,std::bit_cast<uint64_t>(loadgate_.waited_ms)});
    }
    void loadgate_snapshot(live::Device& device,uint64_t generation,uint64_t epoch) {
        if(!loadgate_observing_.load())return;
        const auto status=device.pso_status();
        // The render thread must never take phase_mutex_: its owner may be waiting for queue space.
        std::lock_guard lock(loadgate_snapshot_mutex_);
        loadgate_snapshot_={generation,epoch,status.value_or(live::PsoGateStatus{}),true,status.has_value()};
    }
    void phase_changed(uint32_t id,const char* source) {
        if(loadgate_.started && !loadgate_.released)log_loadgate(live::LoadGateResult::bypass,"phase_changed");
        const auto epoch=++phase_epoch_;
        loadgate_.phase(epoch);
        loadgate_phase_id_=id;
        loadgate_observing_.store(loadgate_.capable);
        core::diagnostic_log("PSO_PHASE phase=%s id=%u epoch=%llu source=%s\n",live::pso_phase_name(id).c_str(),id,epoch,source);
        queue_.push({live::Op::pso_phase,0,0,id,0,0,epoch});
    }
    std::thread thread_;
    std::mutex stop_mutex_;
    mutable std::mutex timings_mutex_;
    std::map<uint64_t, live::Timing> timings_;
    uint64_t frame_ = 1;
    uint32_t shown_width_{}, shown_height_{};
    mutable std::mutex clears_mutex_;
    live::ClearDiagnostics clears_;
    live::RecordingArena arenas_[2];
    unsigned arena_=0;   // the producer's: flips per frame handed over, so an undrawn update's batches join the next drawn frame
    uint64_t drawn_=0;   // the last frame handed over; undrawn updates leave gaps in the frame numbers
    // Race frame skipping (live/race_skip.h). One frames.csv row per guest update, drawn or not.
    bool race_skip_=false,skip_now_=false,race_was_running_=false;
    live::RaceCatchup catchup_;
    void log_race_skip() {
        core::diagnostic_log("LIVE race_skip total=%llu race_frames=%llu race_skips=%llu resyncs=%llu blocked=%llu undrawn_ms=%.2f speed=%.3f\n",
            catchup_.total_skips(),catchup_.race_frames(),catchup_.race_skips(),catchup_.resyncs(),catchup_.blocked(),catchup_.undrawn_ms(),catchup_.speed());
    }
    void race_decide() {
        catchup_.rate(logic_rate());
        const bool running=frame_running_.load(std::memory_order_relaxed);
        const double now=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if(race_was_running_ && !running && catchup_.race_skips())log_race_skip();
        race_was_running_=running;
        const auto decision=catchup_.next(now,running);
        skip_now_=decision.skip;race_wait_ms_=decision.wait_ms;
        if(!running)return;
        {std::lock_guard lock(timings_mutex_);timings_[frame_].race_late_ms=catchup_.late_ms();}
        if(catchup_.race_skips() && !(catchup_.race_frames()%600))log_race_skip();
    }
    void publish(live::Device& device) {
        for (auto timing : device.poll()) {
            {
                std::lock_guard lock(timings_mutex_);
                timing.endframe_wait_ms = timings_[timing.frame].endframe_wait_ms;
                timing.record_ms = timings_[timing.frame].record_ms;
                timing.unsupported_clear_targets = timings_[timing.frame].unsupported_clear_targets;
                timing.pso_loadgate_held = timings_[timing.frame].pso_loadgate_held;
                timing.race_late_ms = timings_[timing.frame].race_late_ms;
                timing.present_interval_ms = timings_[timing.frame].present_interval_ms;
                timing.present_jitter_ms = timings_[timing.frame].present_jitter_ms;
                timing.motion_error_ms = timings_[timing.frame].motion_error_ms;
                timings_[timing.frame] = timing;
            }
            queue_.complete(timing.frame);
        }
        // Deferred Presents can follow GPU completion; metrics must not delay queue_.complete().
        for(const auto& frame:device.take_pacing()) {
            std::lock_guard lock(timings_mutex_);auto& t=timings_[frame.frame];const auto& v=frame.values;
            t.present_interval_ms=std::max(t.present_interval_ms,v.present_interval_ms);
            t.present_jitter_ms=std::max(t.present_jitter_ms,v.present_jitter_ms);
            t.motion_error_ms=std::max(t.motion_error_ms,v.motion_error_ms);
        }
        for(bool native:{false,true})for (auto& [frame, image] : device.take_dumps(native)) {
            std::filesystem::create_directories(dump_.directory);
            live::write_png(dump_.directory / (live::dump_stem(frame) + (native?"-native.png":".png")), image);
            uint64_t nonblack=0;for(size_t i=0;i<image.bgra.size();i+=4)nonblack+=(image.bgra[i]|image.bgra[i+1]|image.bgra[i+2])!=0;
            core::diagnostic_log("LIVE dump_pixels frame=%llu surface=%s size=%ux%u nonblack=%llu\n",frame,native?"native-before-present":"output-after-blit",image.width,image.height,nonblack);
        }
    }
    void run(std::promise<void> initialized) {
        try {
            if (!SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL) ||
                SetThreadIdealProcessor(GetCurrentThread(), DWORD(std::countr_zero(host_processor_mask(1)))) == DWORD(-1))
                throw std::runtime_error("cannot configure live render thread");
            SetThreadDescription(GetCurrentThread(), L"Core render");
            live::Device device(options_);
            const auto& effective=device.options();
            options_.scale_x=effective.scale_x;options_.scale_y=effective.scale_y;
            options_.width=effective.width;options_.height=effective.height;
            device.prepare();
            if(device.closed())throw std::runtime_error("window-closed");
            initialized.set_value();
            bool presented = false;
            uint64_t loadgate_generation=0,loadgate_epoch=0;
            const bool frame_pump=live::l4_config().flags&live::l4_pump;
            const auto pump=[&] {
                device.messages();if(device.closed())throw std::runtime_error("window-closed");publish(device);
            };
            for (;;) {
                if(!frame_pump)pump();
                live::Command command;
                if (queue_.pop(command)) {
                    switch (command.type) {
                    case live::Op::clear: {
                        const auto& clear = *reinterpret_cast<const live::Clear*>(command.e);
                        device.clear(clear); break;
                    }
                    case live::Op::recorder:
                        // The guest waits for the frame before the one it ends. With time pacing's images between two frames the
                        // renderer may reach that end well after the guest: this says the older frame is done as soon as it is.
                        if(device.time_paced())publish(device);
                        device.record(*reinterpret_cast<const live::RecordedBatch*>(command.e),command.flags&4);break;
                    case live::Op::readback:{auto& request=*reinterpret_cast<ReadbackRequest*>(command.e);
                        try {device.readback_memory(request.address,request.length);request.completed.set_value();}
                        catch(...){request.completed.set_exception(std::current_exception());throw;}break;}
                    case live::Op::pso_phase:device.pso_phase(command.a,false);loadgate_epoch=command.e;break;
                    case live::Op::pso_loadgate_begin:loadgate_generation=command.e;break;
                    case live::Op::pso_loadgate_end:device.pso_loadgate_end(std::bit_cast<double>(command.e));break;
                    case live::Op::pso_record_phase:device.pso_record_phase(command.a);break;
                    case live::Op::pso_calib:device.pso_calib(command.a);break;
                    case live::Op::pso_gpnext:device.pso_gpnext(command.a);break;
                    case live::Op::pso_gate: {
                        auto& completed=*reinterpret_cast<std::promise<void>*>(command.e);
                        try {device.pso_gate();if(device.closed())throw std::runtime_error("window-closed");completed.set_value();}
                        catch(...){completed.set_exception(std::current_exception());throw;}break;
                    }
                    case live::Op::end_frame:
                        {live::Recording stats;{std::lock_guard lock(timings_mutex_);stats=timings_[command.e].recording;}device.record_stats(stats);}
                        device.interp_enable(!(command.flags&16));
                        device.frame_racing(command.flags&1,command.flags&2,command.flags&8);
                        device.photo_paused(command.flags&4);
                        if(device.time_paced())publish(device);
                        device.end_frame(command.e, command.a, command.b, dump_.frames.contains(command.e));
                        if(frame_pump)pump();
                        presented = true; break;
                    case live::Op::resize: device.resize(command.a, command.b); break;
                    case live::Op::shutdown: device.drain(); publish(device); return;
                    default: throw std::runtime_error("unknown live command");
                    }
                    if(loadhook_ && (command.type==live::Op::end_frame || command.type==live::Op::pso_phase || command.type==live::Op::pso_loadgate_begin))
                        loadgate_snapshot(device,loadgate_generation,loadgate_epoch);
                    continue;
                }
                if(frame_pump)pump();
                HANDLE events[] = {queue_.event(), device.completion_event()};
                // Repeat the last image at the display rate while the guest keeps its existing 60 Hz cadence.
                if (presented && options_.window && options_.vsync && !events[1] && device.can_repeat()) {
                    device.end_frame(0);if(frame_pump)pump();continue;
                }
                const DWORD count = events[1] ? 2 : 1;
                // S5B-P1: a deferred interpolation present bounds the wait (INFINITE when interpolation is off).
                const auto result = MsgWaitForMultipleObjectsEx(count, events, device.service(), QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                if (result == WAIT_FAILED) throw std::runtime_error("live render wait failed");
            }
        } catch (...) {
            auto error = std::current_exception(); queue_.close(error);
            try { initialized.set_exception(error); } catch (const std::future_error&) {}
        }
    }
    void stop() {
        std::lock_guard lock(stop_mutex_);
        pso_active_.store(false);
        queue_.close();
        if (thread_.joinable()) thread_.join();
    }
    void frame_log_header(FILE* file) const override {
        std::fprintf(file, ",render_ms,endframe_wait_ms,gpu_ms,present_ms,unsupported_clear_targets,record_ms,draws_submitted,pso_misses,pso_count,shader_misses,unknown_state_words,conflict_stalls,foreign_targets,draws_skipped_not_ready");
        stage_log(file);
        texture_log(file);
        target_log(file);
        phase_log(file);compilation_log(file);recording_log(file);texture_work_log(file);tex1_log(file);
        std::fprintf(file,",pso_phase_id,pso_gate_ms,pso_loadgate_held,pso_warm_pending,interp_frames,interp_ms,interp_fallbacks");
        tail1_log(file);
        std::fprintf(file,",present_held,begin_ms,fence_lag_ms,race_skipped,race_late_ms");
        std::fprintf(file,",present_interval_ms,present_jitter_ms,motion_error_ms");
    }
    void frame_log_row(FILE* file, uint64_t frame) const override {
        std::lock_guard lock(timings_mutex_);
        const auto it = timings_.find(frame);
        auto timing = it == timings_.end() ? live::Timing{} : it->second;timing.frame=frame;
        std::fprintf(file, ",%.6f,%.6f,%.6f,%.6f,%llu", timing.render_ms, timing.endframe_wait_ms, timing.gpu_ms,
            timing.present_ms, timing.unsupported_clear_targets);
        std::fprintf(file, ",%.6f,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu",timing.record_ms,timing.draws_submitted,timing.pso_misses,timing.pso_count,timing.shader_misses,timing.unknown_state_words,timing.conflict_stalls,timing.foreign_targets,timing.draws_skipped_not_ready);
        stage_log(file,&timing.stages);
        texture_log(file,&timing.textures);
        target_log(file,&timing.targets);
        phase_log(file,&timing);compilation_log(file,&timing);recording_log(file,&timing.recording);texture_work_log(file,&timing.texture_work);tex1_log(file,&timing.tex1_work);
        std::fprintf(file,",%u,%.6f,%llu,%llu,%llu,%.6f,%llu",timing.pso_phase_id,timing.pso_gate_ms,timing.pso_loadgate_held,timing.pso_warm_pending,timing.interp_frames,timing.interp_ms,timing.interp_fallbacks);
        tail1_log(file,&timing.recording);
        std::fprintf(file,",%llu,%.6f,%.6f,%llu,%.6f",timing.present_held,timing.begin_ms,timing.fence_lag_ms,timing.race_skipped,timing.race_late_ms);
        std::fprintf(file,",%.6f,%.6f,%.6f",timing.present_interval_ms,timing.present_jitter_ms,timing.motion_error_ms);
    }
public:
    bool pso_loadgate_enabled() const override {return loadhook_ && (pso1_&live::pso1_gate) && pso_active_.load();}
    void pso_loadgate_constructed(live::LoadGateGuest guest) override {
        if(!pso_loadgate_enabled())return;
        std::lock_guard lock(phase_mutex_);
        if(loadgate_.started && !loadgate_.released)log_loadgate(live::LoadGateResult::bypass,"race_changed");
        loadgate_.solo=loadgate_solo_;
        loadgate_.constructed(guest);gated_epoch_=UINT64_MAX;++loadgate_revision_;
        loadgate_observing_.store(loadgate_.capable);
        queue_.push({live::Op::pso_loadgate_begin,0,0,0,0,0,loadgate_.generation});
        // The constructor runs before the course archive opens, so `phase=` here is still the previous phase; the
        // course phase the race implies is logged separately.
        const auto expected=live::loadgate_phase(guest);
        core::diagnostic_log("PSO_LOADGATE constructed kind=%u variant=%u table=0x%08X mode=%u course=%u expected=%s capable=%d legacy=%d solo_rule=%d\n",
            guest.kind,guest.variant,guest.table,guest.mode,guest.course,expected?live::pso_phase_name(*expected).c_str():"none",
            int(loadgate_.capable),int(guest.legacy),int(loadgate_solo_));
        if(!loadgate_.capable)log_loadgate(live::LoadGateResult::bypass,guest.unexpected?"invalid_guest":"unsupported_mode");
    }
    bool pso_loadgate(live::LoadGateGuest guest) override {
        if(!pso_loadgate_enabled())return false;
        queue_.rethrow();
        std::lock_guard lock(phase_mutex_);
        {std::lock_guard snapshot_lock(loadgate_snapshot_mutex_);loadgate_.snapshot=loadgate_snapshot_;}
        const double now=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const auto result=loadgate_.poll(guest,pso_phase_.id,now,frame_);
        if(result==live::LoadGateResult::rephase) {
            // B1: the final loading poll arrived without the race's course phase (archive not (re)opened yet).
            const auto from=pso_phase_.id;
            const auto id=pso_phase_.change(loadgate_.requested_phase);
            if(!id) { // Cannot happen for a course mismatch; never hold without a new epoch.
                loadgate_.capable=false;loadgate_.released=false;loadgate_observing_.store(false);
                gated_epoch_=UINT64_MAX;++loadgate_revision_;
                log_loadgate(live::LoadGateResult::bypass,"rephase_noop");return false;
            }
            core::diagnostic_log("PSO_LOADGATE rephase from=%s to=%s course=%u variant=%u generation=%llu\n",
                live::pso_phase_name(from).c_str(),live::pso_phase_name(*id).c_str(),guest.course,guest.variant,loadgate_.generation);
            phase_changed(*id,"loadgate");
            std::lock_guard timing_lock(timings_mutex_);timings_[frame_].pso_loadgate_held=1;return true;
        }
        if(result==live::LoadGateResult::hold) {
            std::lock_guard timing_lock(timings_mutex_);timings_[frame_].pso_loadgate_held=1;return true;
        }
        if(result!=live::LoadGateResult::pass) {
            loadgate_observing_.store(false);
            gated_epoch_=loadgate_.released?phase_epoch_.load():UINT64_MAX;
            ++loadgate_revision_;
            log_loadgate(result,result==live::LoadGateResult::bypass?"fail_open":"final_loading");
        }
        return false;
    }
    void pso_archive(std::string_view name) override {
        if(!pso1_ || !pso_active_.load())return;
        std::lock_guard lock(phase_mutex_);if(auto id=pso_phase_.open(name))phase_changed(*id,"archive");
    }
    // F4b: the producer saw a committed race request; promote that course before its archive opens. The archive
    // still owns the phase/epoch, PSO1 attribution and the LOADHOOK gate.
    void pso_calib(uint32_t id) override {
        if(!pso1_ || !pso_active_.load())return;
        live::pso_phase_mask(id);
        std::lock_guard lock(phase_mutex_);
        if(id==pso_phase_.id)return;
        queue_.push({live::Op::pso_calib,0,0,id});
    }
    // B7: the previous Grand Prix race ended; reorder the next course's warm jobs (render thread). No phase change.
    void pso_gpnext(uint32_t id) override {
        if(!pso1_ || !pso_active_.load())return;
        live::pso_phase_mask(id);
        queue_.push({live::Op::pso_gpnext,0,0,id});
    }
    void frame_racing(bool racing,bool running,bool paused) override {frame_racing_.store(racing,std::memory_order_relaxed);frame_running_.store(running,std::memory_order_relaxed);frame_paused_.store(paused,std::memory_order_relaxed);}
    void photo_paused(bool paused) override {photo_flags_=paused?4:0;}
    bool pso_racing(bool racing) override {
        if(!pso1_ || !pso_active_.load())return false;
        if(last_racing_==racing && observed_epoch_==phase_epoch_.load() && observed_loadgate_revision_==loadgate_revision_.load())return false;
        std::lock_guard lock(phase_mutex_);
        const auto previous=observed_epoch_;
        if(!racing && loadgate_.capable) {
            if(loadgate_.started && !loadgate_.released)log_loadgate(live::LoadGateResult::bypass,"race_destroyed");
            loadgate_.constructed({});++loadgate_revision_;
            loadgate_observing_.store(false);
        }
        if(auto id=pso_phase_.racing(racing))phase_changed(*id,"menus");
        last_racing_=racing;observed_epoch_=phase_epoch_.load();
        const bool changed=observed_loadgate_revision_!=loadgate_revision_.load();observed_loadgate_revision_=loadgate_revision_.load();
        return changed || previous!=observed_epoch_ || (racing && pso_phase_.id && (pso1_&live::pso1_gate) && gated_epoch_!=observed_epoch_);
    }
    void pso_gate() override {
        std::promise<void> completed;auto done=completed.get_future();
        {std::lock_guard lock(phase_mutex_);
            // The producer flushed its older batch before this metadata marker.
            queue_.push({live::Op::pso_record_phase,0,0,pso_phase_.id});
            const auto epoch=phase_epoch_.load();
            if(!last_racing_ || !pso_phase_.id || !(pso1_&live::pso1_gate) || gated_epoch_==epoch || loadgate_.defers_fallback())return;
            gated_epoch_=epoch;queue_.push({live::Op::pso_gate,0,0,0,0,0,reinterpret_cast<uint64_t>(&completed)});}
        while(done.wait_for(std::chrono::milliseconds(10))!=std::future_status::ready)queue_.rethrow();
        done.get();
    }
    explicit LiveBackend(bool warp,const std::filesystem::path& asset_root) {
        live::dpi::enable_process_awareness(); // B2: physical monitor sizes for the aspect shape and the window
        if(pso1_)options_.pso_statistics=std::make_shared<live::Pso1Statistics>();
        options_.asset_root=asset_root;
        options_.overlay=live::overlay_source(); // achievement UI, registered by core before the backend
        options_.tap=std::string(env("CORE_LIVE_TAP"));
        if(!options_.tap.empty())live::FrameSelection{options_.tap,"CORE_LIVE_TAP"};
#if CORE_CAPTURE_MODE == 3
        options_.texture_diagnostics=true;
#endif
        const auto diagnostic=env("CORE_LIVE_DIAGNOSTIC",options_.texture_diagnostics?"1":"0");
        if(diagnostic!="0" && diagnostic!="1")throw std::runtime_error("CORE_LIVE_DIAGNOSTIC must be 0 or 1");
        options_.texture_diagnostics=diagnostic=="1";
        const auto samples = env("CORE_LIVE_CLEAR_FRAMES", "120");
        uint32_t count{};
        const auto [end, error] = std::from_chars(samples.data(), samples.data() + samples.size(), count);
        if (error != std::errc{} || end != samples.data() + samples.size() || count > 10000)
            throw std::runtime_error("CORE_LIVE_CLEAR_FRAMES must be 0..10000");
        clears_ = live::ClearDiagnostics(count);
        options_.warp = warp;
        bool valid_percent=false;
        options_.resolution_scale=live::resolution_percent(setting("CORE_RESOLUTION_SCALE","resolution_scale","0"),valid_percent);
        if(!valid_percent)core::diagnostic_log("LIVE warning: invalid CORE_RESOLUTION_SCALE / resolution_scale; using Original (0)\n");
        options_.anisotropy=live::anisotropy_config();
        options_.shadow_scale=live::shadow_scale_config();
        options_.msaa=live::msaa_config();
        options_.transparency_aa=live::transparency_aa_config();
        if(!live::radial_blur_config())core::diagnostic_log("LIVE radial_blur off\n"); // Validated here; read by sub_82446B80.
        const auto scale = setting("CORE_RENDER_SCALE", "core_render_scale", "");
        const bool integer_override=std::getenv("CORE_RENDER_SCALE") || settings_file().contains("core_render_scale");
        options_.percent_scale=!integer_override;
        // "<x>x<y>", each axis 1..4 (2x1 and 4x2 verified; others experimental).
        if (integer_override && (scale.size() != 3 || scale[1] != 'x' || scale[0] < '1' || scale[0] > '4' || scale[2] < '1' || scale[2] > '4'))
            throw std::runtime_error("CORE_RENDER_SCALE / core_render_scale must be <x>x<y> with each axis 1..4");
        if(integer_override){options_.scale_x = uint32_t(scale[0] - '0'); options_.scale_y = uint32_t(scale[2] - '0');}
        const auto fullscreen = setting("CORE_WINDOW_MODE", "fullscreen", "1");  // file: 1 borderless (default, as upstream), 0 windowed
        const auto style = fullscreen == "1" ? std::string_view("borderless") : fullscreen == "0" ? std::string_view("windowed") : fullscreen;
        if (style == "borderless") options_.borderless = true;
        else if (style != "windowed") throw std::runtime_error("CORE_WINDOW_MODE must be windowed or borderless (fullscreen=1 or 0)");
        const auto vsync = setting("CORE_VSYNC", "vsync", "0");  // default off, as upstream
        options_.screenshot_directory=std::filesystem::path(setting("CORE_SCREENSHOT_DIRECTORY","screenshot_directory","screenshots"));
        if(options_.screenshot_directory.is_relative())options_.screenshot_directory=executable_directory()/options_.screenshot_directory;
        const auto screenshot_key=setting("CORE_SCREENSHOT_KEY","screenshot_key","PrintScreen");
        const auto key=live::screenshot::parse_key(screenshot_key,player1_keys().used);options_.screenshot_key=key.code;
        if(!key.reason.empty())diagnostic_log("LIVE screenshot key=%.*s rejected: %.*s; using PrintScreen\n",int(screenshot_key.size()),screenshot_key.data(),int(key.reason.size()),key.reason.data());
        const auto screenshot_format=setting("CORE_SCREENSHOT_FORMAT","screenshot_format","bmp");bool valid_format=false;
        options_.screenshot_format=live::screenshot::parse_format(screenshot_format,valid_format);
        if(!valid_format)diagnostic_log("LIVE screenshot format=%.*s unknown; using bmp\n",int(screenshot_format.size()),screenshot_format.data());
        const auto title_stats = setting("CORE_TITLE_STATS", "title_stats", "1");
        if (title_stats == "1") options_.title_stats = true;
        else if (title_stats != "0") throw std::runtime_error("CORE_TITLE_STATS / title_stats must be 0 or 1");
        // CORE_LIVE_INTERP / settings.ini live_interp = on | off: logic stays at 60 Hz, images follow the display.
        options_.interp = live::interp::parse_mode(setting("CORE_LIVE_INTERP", "live_interp", "on"));
        if (vsync == "0") options_.vsync = false;
        else if (vsync != "1") throw std::runtime_error("CORE_VSYNC / vsync must be 0 or 1");
        race_skip_ = live::race_frameskip_enabled(setting("CORE_RACE_FRAMESKIP", "race_frameskip", "on")) && options_.tap.empty();
        configure_aspect();
    }
    // W1 widescreen. The guest's logical back-buffer width is decided once, before the guest creates its device:
    // the title copies it into its own records (sub_8249B068) before CreateDevice, which is when the window exists.
    void configure_aspect() {
        const auto size = setting("CORE_WINDOW_SIZE", "window_size", "");  // windowed client size "<w>x<h>"
        if (!size.empty()) {
            uint32_t w{}, h{};
            if (!live::parse_size(size, w, h)) throw std::runtime_error("CORE_WINDOW_SIZE / window_size must be <w>x<h>, each 160..16384");
            options_.width = w; options_.height = h;
        }
        live::AspectChoice choice;
        const auto mode = setting("CORE_ASPECT_RATIO", "aspect_ratio", "auto");
        if (mode == "16:9") choice.wide = false;
        else if (mode != "auto") core::diagnostic_log( "LIVE warning: invalid CORE_ASPECT_RATIO / aspect_ratio (auto or 16:9); using auto\n");
        const auto ratio = setting("CORE_ASPECT_OVERRIDE", "aspect_override", "");
        if (!ratio.empty() && !live::parse_ratio(ratio, choice.ratio_width, choice.ratio_height))
            core::diagnostic_log( "LIVE warning: invalid CORE_ASPECT_OVERRIDE / aspect_override (<w>:<h>); using the window shape\n");
        const auto align = setting("CORE_UI_ALIGN", "ui_align", "edge");
        if (align == "center") choice.ui_center = true;
        else if (align != "edge") core::diagnostic_log( "LIVE warning: invalid CORE_UI_ALIGN / ui_align (edge or center); using edge\n");
        // The presentation shape: the display when borderless (the window opens at 0,0 on that monitor), else the
        // requested client size.
        uint32_t shape_width = options_.width, shape_height = options_.height;
        const char* source = "window";
        if (options_.borderless) {
            MONITORINFO monitor{sizeof(monitor)};
            if (GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &monitor)) {
                shape_width = uint32_t(monitor.rcMonitor.right - monitor.rcMonitor.left);
                shape_height = uint32_t(monitor.rcMonitor.bottom - monitor.rcMonitor.top);
                source = "display";
            }
        }
        else if (choice.wide && options_.window) {
            // A window can later go full screen on its display (Alt+Enter) or be resized: the frame takes the wider
            // of the two shapes, and a narrower window shows its middle (live crop, aspect.h visible_width).
            MONITORINFO monitor{sizeof(monitor)};
            if (GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &monitor)) {
                const uint32_t w = uint32_t(monitor.rcMonitor.right - monitor.rcMonitor.left), h = uint32_t(monitor.rcMonitor.bottom - monitor.rcMonitor.top);
                if (h && shape_height && uint64_t(w) * shape_height > uint64_t(shape_width) * h) {
                    shape_width = w; shape_height = h; source = "window+display";
                }
            }
        }
        if (choice.ratio_width) source = "override";
        options_.guest_width = live::logical_width(choice, shape_width, shape_height);
        options_.ui_center = choice.ui_center;
        char line[256];
        std::snprintf(line, sizeof(line), "LIVE aspect mode=%s source=%s shape=%ux%u ratio=%u:%u logical=%ux720 race_width=%u ui_align=%s\n",
            choice.wide ? "auto" : "16:9", source, shape_width, shape_height, choice.ratio_width, choice.ratio_height,
            options_.guest_width, live::race_width(options_.guest_width), choice.ui_center ? "center" : "edge");
        aspect_summary_ = line; // printed when the device is created
    }
    std::string aspect_summary_;
    ~LiveBackend() override { stop(); }
    bool renders() const override { return true; }
    uint32_t logical_width() const override { return options_.guest_width; }
    bool ui_center() const override { return options_.ui_center; }
    void texture_reader(live::TextureReader reader) override {
        if(thread_.joinable())throw std::runtime_error("live texture reader changed after create");
        options_.texture_reader=std::move(reader);
    }
    void texture_writer(live::TextureWriter writer) override {
        if(thread_.joinable())throw std::runtime_error("live texture writer changed after create");options_.texture_writer=std::move(writer);
    }
    void gpu_written(uint32_t address,uint32_t length) override {
        std::lock_guard lock(gpu_ranges_mutex_);gpu_ranges_.emplace(live::physical_offset(address),length);
    }
    void readback(uint32_t address,uint32_t length) override {
        if(!thread_.joinable() || !length)return;
        {std::lock_guard lock(gpu_ranges_mutex_);const auto first=live::physical_offset(address);
            if(std::none_of(gpu_ranges_.begin(),gpu_ranges_.end(),[&](auto r){return live::TextureRange{r.first,r.second}.overlaps(first,length);}))return;}
        ReadbackRequest request{address,length};auto done=request.completed.get_future();
        queue_.push({live::Op::readback,0,0,0,0,0,reinterpret_cast<uint64_t>(&request)});
        while(done.wait_for(std::chrono::milliseconds(10))!=std::future_status::ready)queue_.rethrow();
        done.get();
    }
    void create(uint32_t width, uint32_t height) override {
        if (thread_.joinable()) throw std::runtime_error("live backend already created");
        diagnostic_log("%s", aspect_summary_.c_str());
        if (race_skip_) diagnostic_log("LIVE race_skip enabled=1\n");
        NullBackend::create(width, height);
        std::promise<void> initialized; auto ready = initialized.get_future();
        thread_ = std::thread([this, initialized = std::move(initialized)]() mutable { run(std::move(initialized)); });
        ready.get();
        pso_active_.store(true);
        resize(width, height);
    }
    void resize(uint32_t width, uint32_t height) override { queue_.push({live::Op::resize, 0, 0, width, height}); }
    void clear(const live::Clear& clear) override {
        auto& arena = arenas_[arena_];
        auto* payload = new (arena.allocate(sizeof(live::Clear))) live::Clear(clear);
        if (!clear.rectangles.empty()) {
            auto* rectangles = static_cast<live::Rect*>(arena.allocate(clear.rectangles.size_bytes()));
            std::memcpy(rectangles, clear.rectangles.data(), clear.rectangles.size_bytes());
            payload->rectangles = {rectangles, clear.rectangles.size()};
        }
        { std::lock_guard lock(clears_mutex_); clears_.clear(frame_, clear); }
        queue_.push({live::Op::clear, 0, 0, 0, 0, 0, reinterpret_cast<uint64_t>(payload)});
    }
    void record(std::span<const capture::Command> commands,std::span<const std::byte> bytes) override {
        auto& arena=arenas_[arena_];
        auto* copy=static_cast<capture::Command*>(arena.allocate(commands.size_bytes()));std::memcpy(copy,commands.data(),commands.size_bytes());
        auto* payload=static_cast<std::byte*>(arena.allocate(bytes.size()));if(!bytes.empty())std::memcpy(payload,bytes.data(),bytes.size());
        auto* batch=new(arena.allocate(sizeof(live::RecordedBatch))) live::RecordedBatch{{copy,commands.size()},{payload,bytes.size()}};
        queue_.push({live::Op::recorder,photo_flags_,0,0,0,0,reinterpret_cast<uint64_t>(batch)});
    }
    void record(capture::Stream& filled) override {
        auto& arena=arenas_[arena_];auto& s=arena.take();
        if(live::l4c_config().check && filled.in_flight)throw std::runtime_error("L4C handover of in-flight stream");
        std::swap(s,filled);s.in_flight=true;
        auto* batch=new(arena.allocate(sizeof(live::RecordedBatch))) live::RecordedBatch{s.commands,s.data};
        queue_.push({live::Op::recorder,photo_flags_,0,0,0,0,reinterpret_cast<uint64_t>(batch)});
    }
    void record_stats(const live::Timing::Recording& stats) override {
        auto r=stats;const auto wakeups=queue_.take_wakeups();if(live::l4c_config().flags&live::l4c_counters)r.rec_wakeups=wakeups;
        std::lock_guard lock(timings_mutex_);timings_[frame_].record_ms=r.record_ms;timings_[frame_].recording=r;
    }
    void shown_area(uint32_t width, uint32_t height) override { shown_width_ = width; shown_height_ = height; }
    bool race_skip_next() const override { return skip_now_; }
    void present() override {
        // The next producer arena may be reused only after its GPU fence, never merely after dequeue.
        // An undrawn update tells the renderer nothing: its batches stay in this arena and belong to the next drawn frame.
        const bool skipped = skip_now_;
        const auto waited = skipped ? 0.0 : queue_.end_frame(frame_, shown_width_, shown_height_, (frame_racing_.load(std::memory_order_relaxed) ? 1 : 0) | (frame_running_.load(std::memory_order_relaxed) ? 2 : 0) | (frame_paused_.load(std::memory_order_relaxed) ? 8 : 0) | photo_flags_, drawn_, logic_rate());
        uint64_t unsupported;
        { std::lock_guard lock(clears_mutex_); unsupported = clears_.frame_unsupported(); }
        {
            std::lock_guard lock(timings_mutex_);
            timings_[frame_].frame=frame_;timings_[frame_].endframe_wait_ms = waited;
            timings_[frame_].unsupported_clear_targets = unsupported;
            timings_[frame_].race_skipped = skipped;
        }
        queue_.rethrow(); if (race_skip_) race_decide(); NullBackend::present();
        logic_rate_present(skipped);
        bool window_begin = false;
#ifdef CORE_IMPORT_METRICS
        window_begin = window_begin_ && window_first_frame_ == frame_;
#endif
        { std::lock_guard lock(clears_mutex_); clears_.end_frame(frame_, window_begin); }
        if (!skipped) { drawn_=frame_; arena_^=1; arenas_[arena_].reset(); }
        ++frame_;
    }
    void freeze_statistics() override { NullBackend::freeze_statistics(); stop(); }
    void report() const override {
        NullBackend::report();
        uint64_t unsupported;
        {
            std::lock_guard lock(clears_mutex_);
#ifdef CORE_IMPORT_METRICS
            if (window_begin_) clears_.window_end(window_last_frame_);
#endif
            unsupported = clears_.total_unsupported();
        }
        diagnostic_log("LIVE backend=%s internal=%ux%u output=%ux%u frames_in_flight=2 unsupported_clear_targets=%llu\n",
            options_.warp ? "warp" : "d3d12", options_.scale_x.extent(options_.guest_width), options_.scale_y.extent(720),
            options_.width, options_.height, unsupported);
        if(options_.pso_statistics) {
            std::lock_guard lock(options_.pso_statistics->mutex);
            for(uint32_t id=0;id<options_.pso_statistics->phases.size();++id) {
                const auto& c=options_.pso_statistics->phases[id];
                if(c.prepared || c.hit || c.miss || c.skip)diagnostic_log("LIVE_PSO1 phase=%s prepared=%llu hit=%llu miss=%llu skip=%llu\n",live::pso_phase_name(id).c_str(),c.prepared,c.hit,c.miss,c.skip);
            }
        }
        {
            std::lock_guard lock(timings_mutex_);uint64_t draws=0,misses=0,shaders=0,unknown=0,conflicts=0,foreign=0,psos=0,skipped=0;double recorded=0;
            for(auto [frame,t]:timings_){draws+=t.draws_submitted;misses+=t.pso_misses;shaders+=t.shader_misses;unknown+=t.unknown_state_words;conflicts+=t.conflict_stalls;foreign+=t.foreign_targets;psos=std::max(psos,t.pso_count);recorded+=t.record_ms;skipped+=t.draws_skipped_not_ready;}
            diagnostic_log("LIVE_L1 draws_submitted=%llu pso_misses=%llu pso_count=%llu shader_misses=%llu unknown_state_words=%llu conflict_stalls=%llu foreign_targets=%llu record_ms=%.6f draws_skipped_not_ready=%llu\n",draws,misses,psos,shaders,unknown,conflicts,foreign,recorded,skipped);
            TextureStats total{};for(const auto& [frame,t]:timings_)for(auto [name,field]:texture_columns)total.*field+=t.textures.*field;
            std::string line="LIVE_L2";for(auto [name,field]:texture_columns)line+=" "+std::string(name)+"="+std::to_string(total.*field);
            diagnostic_log("%s\n",line.c_str());
            TargetStats targets{};for(const auto& [frame,t]:timings_){for(auto [name,field]:target_columns)
                    if(field==&TargetStats::resolve_pending)targets.*field=t.targets.*field;else targets.*field+=t.targets.*field;
                targets.readback_wait_ms+=t.targets.readback_wait_ms;targets.readiness_wait_ms+=t.targets.readiness_wait_ms;targets.texture_bind_ms+=t.targets.texture_bind_ms;}
            line="LIVE_L3";for(auto [name,field]:target_columns)line+=" "+std::string(name)+"="+std::to_string(targets.*field);
            diagnostic_log("%s readback_wait_ms=%.6f readiness_wait_ms=%.6f texture_bind_ms=%.6f\n",line.c_str(),targets.readback_wait_ms,targets.readiness_wait_ms,targets.texture_bind_ms);
            Performance performance{};for(const auto& [frame,t]:timings_)for(auto [name,field]:performance_columns)performance.*field+=t.performance.*field;
            line="LIVE_L4";for(auto [name,field]:performance_columns)line+=" "+std::string(name)+"="+std::to_string(performance.*field);
            Compilation compilation{};
            for(const auto& [frame,t]:timings_){for(auto [name,field]:compilation_columns)compilation.*field+=t.compilation.*field;
                compilation.pso_compile_ms+=t.compilation.pso_compile_ms;compilation.boot_ms+=t.compilation.boot_ms;
                compilation.pso_library_load_ms+=t.compilation.pso_library_load_ms;
                compilation.pso_boot_parallelism=std::max(compilation.pso_boot_parallelism,t.compilation.pso_boot_parallelism);}
            for(auto [name,field]:compilation_columns)line+=" "+std::string(name)+"="+std::to_string(compilation.*field);
            diagnostic_log("%s pso_compile_ms=%.6f boot_ms=%.6f pso_library_load_ms=%.6f pso_boot_parallelism=%llu\n",line.c_str(),compilation.pso_compile_ms,compilation.boot_ms,compilation.pso_library_load_ms,compilation.pso_boot_parallelism);
            live::Recording recording{};
            for(const auto& [frame,t]:timings_) {
                for(auto [name,field]:live::recording_columns)recording.*field+=t.recording.*field;
                for(auto [name,field]:live::tail1_columns)recording.*field+=t.recording.*field;
                recording.record_ms+=t.record_ms;recording.rec_ph_other_ms+=t.recording.rec_ph_other_ms;
                for(size_t i=0;i<recording.phases_ms.size();++i)recording.phases_ms[i]+=t.recording.phases_ms[i];
            }
            line="LIVE_L4C";for(auto [name,field]:live::recording_columns)line+=" "+std::string(name)+"="+std::to_string(recording.*field);
            for(size_t i=0;i<recording.phases_ms.size();++i)line+=" rec_ph_"+std::string(live::rec_phase_names[i])+"_ms="+std::to_string(recording.phases_ms[i]);
            diagnostic_log("%s record_ms=%.6f rec_ph_other_ms=%.6f\n",line.c_str(),recording.record_ms,recording.rec_ph_other_ms);
            diagnostic_log("LIVE_L4E flags=%u rec_writer_pages_cleared=%llu rec_stream_grows=%llu rec_narrow_eligible_draws=%llu rec_narrow_bytes_saved=%llu\n",
                live::l4e_flags(),recording.rec_writer_pages_cleared,recording.rec_stream_grows,recording.rec_narrow_eligible_draws,recording.rec_narrow_bytes_saved);
            line="LIVE_TAIL1 flags="+std::to_string(live::tail1_flags());for(auto [name,field]:live::tail1_columns)line+=" "+std::string(name)+"="+std::to_string(recording.*field);
            diagnostic_log("%s\n",line.c_str());
            live::TextureWork textures{};
            for(const auto& [frame,t]:timings_) {
                for(auto [name,field]:live::texture_work_counts)
                    if(field==&live::TextureWork::tex_heap_bytes || field==&live::TextureWork::tex_heap_chunks)textures.*field=std::max(textures.*field,t.texture_work.*field);
                    else textures.*field+=t.texture_work.*field;
                for(auto [name,field]:live::texture_work_phases)textures.*field+=t.texture_work.*field;
            }
            line="LIVE_L4D";for(auto [name,field]:live::texture_work_counts)line+=" "+std::string(name)+"="+std::to_string(textures.*field);
            for(auto [name,field]:live::texture_work_phases)line+=" "+std::string(name)+"="+std::to_string(textures.*field);
            diagnostic_log("%s\n",line.c_str());
            live::Tex1Work tex1{};
            for(const auto& [frame,t]:timings_) {
                tex1.ph_tex_parallel_ms+=t.tex1_work.ph_tex_parallel_ms;
                tex1.tex_parallel_jobs+=t.tex1_work.tex_parallel_jobs;tex1.tex_early_jobs+=t.tex1_work.tex_early_jobs;
            }
            diagnostic_log("LIVE_TEX1 flags=%u ph_tex_parallel_ms=%.6f tex_parallel_jobs=%llu tex_early_jobs=%llu\n",
                live::tex1_config(),tex1.ph_tex_parallel_ms,tex1.tex_parallel_jobs,tex1.tex_early_jobs);
            live::HoldTotals hold;for(const auto& [frame,t]:timings_)hold.add(t.present_held);
            diagnostic_log("LIVE_HOLD present_held=%llu boot_image=%llu runs=%llu longest_run=%llu\n",hold.held,hold.boot,hold.runs,hold.longest);
        }
        if (env("CORE_FRAME_LOG").empty()) return;
#ifndef CORE_IMPORT_METRICS
        const std::string path(env("CORE_FRAME_LOG"));
        if (FILE* file = std::fopen(path.c_str(), "w")) {
            std::fprintf(file, "frame"); frame_log_header(file); std::fputc('\n', file);
            std::lock_guard lock(timings_mutex_);
            for (const auto& [frame, timing] : timings_) {
                std::fprintf(file, "%llu,%.6f,%.6f,%.6f,%.6f,%llu", frame, timing.render_ms,
                    timing.endframe_wait_ms, timing.gpu_ms, timing.present_ms, timing.unsupported_clear_targets);
                std::fprintf(file,",%.6f,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu",timing.record_ms,timing.draws_submitted,timing.pso_misses,timing.pso_count,timing.shader_misses,timing.unknown_state_words,timing.conflict_stalls,timing.foreign_targets,timing.draws_skipped_not_ready);
                stage_log(file,&timing.stages);texture_log(file,&timing.textures);target_log(file,&timing.targets);phase_log(file,&timing);compilation_log(file,&timing);recording_log(file,&timing.recording);texture_work_log(file,&timing.texture_work);tex1_log(file,&timing.tex1_work);
                std::fprintf(file,",%u,%.6f,%llu,%llu,%llu,%.6f,%llu",timing.pso_phase_id,timing.pso_gate_ms,timing.pso_loadgate_held,timing.pso_warm_pending,timing.interp_frames,timing.interp_ms,timing.interp_fallbacks);tail1_log(file,&timing.recording);std::fprintf(file,",%llu,%.6f,%.6f,%llu,%.6f",timing.present_held,timing.begin_ms,timing.fence_lag_ms,timing.race_skipped,timing.race_late_ms);
                std::fprintf(file,",%.6f,%.6f,%.6f",timing.present_interval_ms,timing.present_jitter_ms,timing.motion_error_ms);std::fputc('\n',file);
            }
            std::fclose(file);
        } else diagnostic_log("FRAME_LOG failed path=%s\n", path.c_str());
#endif
    }
};
}
std::unique_ptr<NullBackend> make_graphics_backend(const char* selection,const std::filesystem::path& asset_root) {
    const auto mode = selection ? std::string_view(selection) : env("CORE_RENDER_BACKEND", "null");
    if (mode == "null") return std::make_unique<NullBackend>();
    if (mode == "d3d12" || mode == "warp") return std::make_unique<LiveBackend>(mode == "warp",asset_root);
    throw std::runtime_error("CORE_RENDER_BACKEND/--render-backend must be null, d3d12, or warp");
}
}
