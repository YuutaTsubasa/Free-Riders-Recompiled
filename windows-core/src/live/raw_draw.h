// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "device.h"
#include <d3d12.h>
#include <deque>
#include <functional>
#include <unordered_map>

namespace core::live {
namespace photo {struct Probe;}
struct AdapterIdentity {
    uint32_t luid_low{},luid_high{},vendor{},device{},subsystem{},revision{};
    uint64_t umd_version{};
    bool operator==(const AdapterIdentity&) const = default;
};
struct PhaseClock;
struct NativeTarget {
    ID3D12Resource* resource{};
    D3D12_RESOURCE_STATES* state{};
    D3D12_CPU_DESCRIPTOR_HANDLE attachment{};
};
// S5B-P2: CPU-believed resource states plus per-segment (one recorded command list) first/last transitions, so a
// recorded list can be re-executed with barrier fix-ups.
struct StateLog {
    struct Segment {std::unordered_map<ID3D12Resource*,D3D12_RESOURCE_STATES> first,last;};
    std::unordered_map<ID3D12Resource*,D3D12_RESOURCE_STATES> current;
    std::deque<Segment> segments;uint64_t base=0; // id of segments.front()
    uint64_t open() {segments.emplace_back();return base+segments.size()-1;}
    void note(ID3D12Resource* r,D3D12_RESOURCE_STATES before,D3D12_RESOURCE_STATES after) {
        if(!segments.empty()){auto& s=segments.back();s.first.try_emplace(r,before);s.last[r]=after;}
        current[r]=after;
    }
    void prune(uint64_t keep_from) {while(base<keep_from && !segments.empty()){segments.pop_front();++base;}}
    const Segment* segment(uint64_t id) const {return id>=base && id-base<segments.size()?&segments[size_t(id-base)]:nullptr;}
};
// S5B-P2: CPU addresses of one draw's VS/PS float constant buffers (256 vec4 each) in the slot's upload memory.
struct DrawConstants {std::byte* vs=nullptr;std::byte* ps=nullptr;};
// B10: the frame being recorded. skipped = draws and blits left out because a PSO or shader was not ready.
struct FrameDraws {uint64_t submitted{},skipped{};};
class RawDraw {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    RawDraw(ID3D12Device*,const Options&,NativeTarget color,NativeTarget depth,PhaseClock&,AdapterIdentity={},photo::Probe* =nullptr);
    ~RawDraw();
    void prepare(const std::function<bool(size_t,size_t,double)>& progress);
    void pso_phase(uint32_t id);
    void pso_record_phase(uint32_t id);
    void pso_calib(uint32_t id);
    void pso_gpnext(uint32_t id);
    void pso_gate(const std::function<bool(PsoGateStatus,double)>& progress);
    std::optional<PsoGateStatus> pso_status();
    void pso_loadgate_end(double ms);
    void begin(ID3D12GraphicsCommandList*,size_t slot,uint64_t completed,uint64_t next_fence,
        std::function<void(uint64_t)> wait);
    void consume(const capture::Command&,std::span<const std::byte>);
    void finish_textures();
    // CORE_MSAA: records the resolve of the guest's multisampled main view into the native colour, if it has new writes.
    void flush_native();
    void timing(Timing&);
    size_t pso_pending();
    FrameDraws frame_draws() const; // valid until timing() starts the next frame
    void gpu_timing(size_t slot,Timing&);
    void readback(uint32_t address,uint32_t length,const std::function<void()>& submit_wait);
    void resume(uint64_t completed,uint64_t next_fence);
    // The guest back-buffer size after a device reset (Device::resize), in stream order (B4 wide resolve).
    void guest_size(uint32_t width,uint32_t height);
    // The logical width the window shows of a wide frame (aspect.h visible_width; 0 = all): the HUD's edges, per frame.
    void visible_width(uint32_t width);
    // Between frames, with the GPU idle and no recorded list left to run again if MSAA or shadow change.
    void gfx_switch(const GfxValues&);
    // Render Size changed (Photo Mode menu): the device's new native colour/depth and scale; every surface starts over.
    void rescale(NativeTarget color,NativeTarget depth,Scale scale_x,Scale scale_y);
    // S5B-P2 interpolation hooks (unused when interpolation is off).
    void state_log(StateLog*);
    void capture_constants(bool);
    std::vector<DrawConstants> take_draw_constants(); // one entry per consumed Op::draw since the last call
};
}
