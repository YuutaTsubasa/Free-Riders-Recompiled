// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Windows.h>
#include <array>
#include <condition_variable>
#include <chrono>
#include <cstdint>
#include <exception>
#include <mutex>
#include <memory>
#include <span>
#include <string>
#include <stdexcept>
#include <vector>
#include "../capture/commands.h"
#include "../capture/recorder.h"
#include "l4d.h"
#include "tex1.h"

namespace core::live {
enum class Op : uint8_t { clear, end_frame, resize, shutdown, recorder, readback, pso_phase, pso_gate, pso_record_phase, pso_loadgate_begin, pso_loadgate_end, pso_calib, pso_gpnext };
// The recorder plan's a,b,c,d,e declaration is 32 B. Keep 24 B by putting d in the payload.
struct Command {
    Op type{};
    uint8_t flags{};
    uint16_t aux{};
    uint32_t a{}, b{}, c{};
    uint64_t e{};
};
static_assert(sizeof(Command) == 24);
static_assert(offsetof(Command,e)==offsetof(capture::Command,value));
struct RecordedBatch {std::span<const capture::Command> commands;std::span<const std::byte> bytes;};
struct RecordingArena {
    // Loading bursts spill into fence-owned blocks; the two base arenas remain 32 MiB.
    static constexpr size_t capacity=32u<<20;
    std::unique_ptr<std::byte[]> bytes;
    std::vector<std::unique_ptr<std::byte[]>> spills;
    size_t used{};
    std::vector<std::unique_ptr<capture::Stream>> streams;
    size_t next_stream{};
    capture::Stream& take() {
        if(next_stream==streams.size())streams.push_back(std::make_unique<capture::Stream>());
        auto& s=*streams[next_stream++];
        if(s.in_flight || !s.commands.empty() || !s.data.empty())throw std::runtime_error("L4C pool stream still in flight");
        return s;
    }
    void reset() {
        used=0;spills.clear();next_stream=0;
        for(auto& s:streams){s->in_flight=false;s->reset();s->recycle_payload();}
    }
    void* allocate(size_t count) {
        const size_t aligned=(used+7)&~size_t(7);
        if(count>capacity-aligned){spills.push_back(std::make_unique<std::byte[]>(count));return spills.back().get();}
        if(!bytes)bytes=std::make_unique<std::byte[]>(capacity);
        used=aligned+count;return bytes.get()+aligned;
    }
};
struct Rect { int32_t left{}, top{}, right{}, bottom{}; };
struct Clear {
    uint32_t flags{}, color{}, stencil{}, native_targets{}, foreign_targets{};
    float depth{};
    Rect clip{};
    std::span<const Rect> rectangles;
};
struct Timing {
    using Recording=core::live::Recording;
    Recording recording;
    uint64_t frame{};
    double render_ms{}, endframe_wait_ms{}, gpu_ms{}, present_ms{};
    uint64_t unsupported_clear_targets{};
    double record_ms{};
    uint64_t draws_submitted{},pso_misses{},pso_count{},shader_misses{},unknown_state_words{},conflict_stalls{},foreign_targets{};
    uint64_t draws_skipped_not_ready{};
    struct Targets {
        uint64_t cache_hits{},created{},alias_binds{},reinterpret_copies{},unsupported_surfaces{},clears{},resolve_copies{},resolve_blits{},unknown_resolve_recipes{};
        uint64_t readback_locks{},requested_samples_1{},requested_samples_2{},requested_samples_4{},unknown_sample_words{},readiness_waits{};
        uint64_t table_binds{},srv_writes{},sampler_writes{},binding_hits{},barriers{};
        uint64_t resolve_texture_binds{},guest_texture_binds{},resolve_guest_binds{},resolve_never_bound{},resolve_pending{};
        double readback_wait_ms{},readiness_wait_ms{},texture_bind_ms{};
    } targets;
    struct Textures {
        uint64_t uploads{},cache_hits{},invalidations{},read_bytes{},read_races{},read_failures{},unknown_formats{};
        uint64_t unsupported_dimensions{},mip_fallbacks{},locked_reads{},sampler_fallbacks{},movie_refreshes{};
        uint64_t white_substitutions{},base_mip_binds{};
    } textures;
    TextureWork texture_work;
    Tex1Work tex1_work;
    struct Stages {
        uint64_t attempted{},native{},shaders_ready{},viewport{},scissor{},pso_ready{},color_write{};
        uint64_t depth_enabled{},blend_enabled{},alpha_enabled{},shader_pending{},pso_pending{},pso_failed{};
        uint64_t vs_pass{},clip_pass{},raster_pass{},samples_pass{},gpu_unmeasured{};
    } stages;
    std::array<double,12> phases_ms{};
    double ph_other_ms{};
    struct Performance {
        uint64_t invalidate_calls{},invalidate_candidates{},invalidate_skips{},binding_misses{},index_uploads{},input_bytes{};
        uint64_t release_resolved_visits{},release_target_visits{},binding_fallback_mismatches{};
    } performance;
    struct Compilation {
        uint64_t pso_precompiled{},pso_library_hits{},pso_library_misses{},pso_unlisted{},pso_budget_skips{},blits_skipped_not_ready{},manifest_shader_missing{};
        double pso_compile_ms{},boot_ms{},pso_library_load_ms{};
        uint64_t pso_boot_parallelism{};
    } compilation;
    struct CompileWait {std::string kind,key;double ms;};
    std::vector<CompileWait> compile_waits;
    bool l4b_active{};
    uint32_t pso_phase_id{};
    double pso_gate_ms{};
    uint64_t pso_loadgate_held{};
    uint64_t pso_warm_pending{};
    // S5B-P1 interpolation (CORE_LIVE_INTERP): blended images presented before this real frame, their CPU render
    // time, and blend slots replaced by repeating the real frame (fallback).
    uint64_t interp_frames{},interp_fallbacks{};
    double interp_ms{};
    // B10: this frame did not reach the screen: 1 = the last complete image was repeated, 2 = the boot image was shown.
    uint64_t present_held{};
    // B10: render-thread time before the frame's list could start (slot fence wait, retired resources), and from
    // submitting the frame until its fence was seen complete. Neither is in render_ms or gpu_ms.
    double begin_ms{},fence_lag_ms{};
    // Race frame skipping: this guest update was not drawn (no render thread timing at all), and how far behind real
    // time the race was when the update ended.
    uint64_t race_skipped{};
    double race_late_ms{};
    double present_interval_ms{},present_jitter_ms{},motion_error_ms{};
};

// One graphics producer, one render consumer; blocking only at capacity or the N=2 frame boundary.
class Queue {
    std::mutex mutex_;
    std::condition_variable space_, frames_;
    std::vector<Command> ring_;
    size_t read_{}, write_{}, size_{};
    uint64_t completed_{};
    bool closed_{},waiting_{};
    bool wake_=bool(l4c_config().flags&l4c_wake);
    uint64_t wakeups_{};
    std::exception_ptr error_;
    HANDLE work_{};
    void check() const {
        if (error_) std::rethrow_exception(error_);
        if (closed_) throw std::runtime_error("render queue closed");
    }
public:
    explicit Queue(size_t capacity = (32 * 1024 * 1024) / sizeof(Command)) : ring_(capacity) {
        if (!capacity) throw std::runtime_error("empty render queue");
        work_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!work_) throw std::runtime_error("cannot create render queue event");
    }
    ~Queue() { CloseHandle(work_); }
    Queue(const Queue&) = delete;
    Queue& operator=(const Queue&) = delete;
    HANDLE event() const { return work_; }
    void push(Command command) {
        std::unique_lock lock(mutex_);
        space_.wait(lock, [&] { return size_ < ring_.size() || closed_; });
        check();
        ring_[write_] = command;
        write_ = (write_ + 1) % ring_.size();
        ++size_;
        if(!wake_ || waiting_){SetEvent(work_);waiting_=false;++wakeups_;}
    }
    bool pop(Command& command) {
        std::lock_guard lock(mutex_);
        if (!size_) {
            if (closed_) { command = {Op::shutdown}; return true; }
            waiting_=true;ResetEvent(work_);
            return false;
        }
        command = ring_[read_];
        read_ = (read_ + 1) % ring_.size();
        --size_;
        space_.notify_one();
        return true;
    }
    void complete(uint64_t frame) {
        std::lock_guard lock(mutex_);
        if (frame < completed_) throw std::runtime_error("render completion moved backwards");
        completed_ = frame;
        frames_.notify_all();
    }
    void wait_frame(uint64_t frame) {
        std::unique_lock lock(mutex_);
        frames_.wait(lock, [&] { return completed_ >= frame || closed_; });
        if (error_) std::rethrow_exception(error_);
        if (completed_ < frame) check();
    }
    // previous: the frame handed over before this one (0: none), when an undrawn race update left a gap in the numbers.
    double end_frame(uint64_t frame, uint32_t width = 0, uint32_t height = 0, uint8_t flags = 0, uint64_t previous = UINT64_MAX, unsigned logic_rate = 1) {
        const auto start = std::chrono::steady_clock::now();
        if(logic_rate>1)flags|=16; // Snapshot this frame's effective rate; the producer may already be in another race at dequeue.
        push({Op::end_frame, flags, 0, width, height, 0, frame}); // flags bit 0: racing, bit 1: race proper, bit 2: photo paused
        if (previous == UINT64_MAX) previous = frame >= 2 ? frame - 1 : 0;
        if (previous) wait_frame(previous);
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    }
    void close(std::exception_ptr error = {}) {
        std::lock_guard lock(mutex_);
        if (error && !error_) error_ = error;
        closed_ = true;
        SetEvent(work_);++wakeups_;
        space_.notify_all(); frames_.notify_all();
    }
    void rethrow() {
        std::lock_guard lock(mutex_);
        if (error_) std::rethrow_exception(error_);
    }
    uint64_t take_wakeups() {std::lock_guard lock(mutex_);return std::exchange(wakeups_,0);}
};
}
