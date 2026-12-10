// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../capture/recorder.h"
#include "../capture/observer.h"
#include "../graphics_backend.h"
#include "../shaders/container.h"
#include "pso_phase.h"
#include <atomic>
#include <cstdlib>

namespace core::live {
// Single graphics producer; foreign writer completions enter the locked mailbox.
class Recorder {
    capture::Recorder recorder_;
    GraphicsBackend& backend_;
    // Host setup and resource observers must not bind the graphics producer.
    std::atomic<uint32_t> owner_{0};
    ReservationLock mutex_;
    capture::Stream pending_,draining_;
    struct Write {uint32_t address,length;uint64_t generation;};
    std::map<uint32_t,std::vector<Write>> writers_;
    uint32_t ring_=0,ring_address_=0,ring_length_=0;
    uint64_t ring_generation_=0;
    std::vector<Write> ring_ranges_;
    struct Program {std::vector<sfr::shaders::PlannedVertexFetch> fetches;};
    std::map<uint32_t,Program> programs_;
    double record_ms_=0;
    const L4CConfig& l4c_=l4c_config();
    RecordingClock clock_{bool(l4c_.flags&l4c_counters)};
    uint32_t batch_draws_=0;
    const uint32_t pso1_=pso1_config();
    const bool calib_=pso_calib_config();
    PsoCalibWatch calib_watch_;
    const bool gpnext_=pso_gpnext_config();
    PsoGpNextWatch gpnext_watch_;
    void pso_gpnext_boundary();
    void pso_boundary();
    void pso_calib_boundary();
    std::vector<std::byte> index_scratch_;
    bool owner() const {return owner_.load(std::memory_order_acquire)==GetCurrentThreadId();}
    uint32_t word(uint32_t);
    std::optional<uint32_t> guest_read(uint64_t address,unsigned width); // checked big-endian scalar
    void queue(capture::Stream&&);
    void queue_locked(capture::Stream&&);
    void flush();
    void drain();
    void handover();
    void batch();
    void check(uint32_t,uint32_t,uint32_t,uint32_t);
    void physical(uint32_t,uint32_t);
    GuestMemory::PhysicalLifetime input_lifetime(uint32_t,uint32_t);
    void targets(uint32_t device);
    struct Timer;
public:
    Recorder(GuestMemory&,GraphicsBackend&);
    void producer(const char* why);
    void site(uint32_t pc,uint32_t lr);
    capture::Call enter(uint32_t,uint32_t,std::array<uint64_t,8>);
    void leave(const capture::Call&,uint32_t);
    void lock(uint32_t,uint32_t,uint32_t);
    void draw(uint32_t,uint32_t,uint32_t,uint32_t,int32_t,bool,uint32_t=0,uint32_t=0,bool=false);
    void end_frame();
    void clear(uint32_t device,uint32_t count,uint32_t rectangles,uint32_t flags,uint32_t color,uint64_t depth,uint32_t stencil);
    void resolve(std::array<uint32_t,8>,uint64_t depth,uint32_t s92,uint32_t s100);
    // W3: layout word for the next draw or clear (ui_layout.h); recorded in that command's value, 0 at 16:9.
    void layout(uint64_t word) {layout_=word;}
    // Race frame skipping (race_skip.h): an undrawn guest update hands the renderer no draws, clears or resolves, and
    // no Present. Everything else still flows: writer and ring bytes, raw constants, shaders, lifetimes. The device
    // state a draw would have sent stays dirty in the guest's masks and the shadow, so the next drawn update sends it,
    // as after any run of state changes without a draw. Call after the backend's present.
    void after_present() {skip_=backend_.race_skip_next();}
    bool skipping() const {return skip_;}
private:
    uint64_t layout_=0;
    bool skip_=false;
    const bool photo_=std::getenv("CORE_PHOTO_PROBE")!=nullptr;
};
}
