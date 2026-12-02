// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "guest_memory.h"
#include "graphics_backend.h"
#include <utility>
#include "capture/observer.h"
#include "live/recorder.h"
#if CORE_CAPTURE_MODE
#include "capture/capture.h"
#endif

namespace core {
class GuestDevice {
public:
    static constexpr uint32_t address = 0x71600000, size = 0x5F00;
    static constexpr uint32_t color = 0x71700000, depth = 0x71701000, presentation = 0x71702000;
    static constexpr uint32_t scratch = 0x71710000, scratch_size = 0x10000, scratch_margin = 0x4000;
    GuestDevice(GuestMemory& memory, GraphicsBackend& backend) : memory_(memory), backend_(backend)
#if CORE_CAPTURE_MODE
        ,capture_(backend.renders()?nullptr:std::make_unique<capture::Capture>(memory))
#endif
    {if(backend.renders())live_=std::make_unique<live::Recorder>(memory,backend);}
    void capture_site(uint32_t pc,uint32_t lr) {
        site_lr_=lr;
        if(live_)live_->site(pc,lr);
#if CORE_CAPTURE_MODE
        else capture_->site(pc,lr);
#endif
    }
    capture::Call capture_enter(uint32_t pc,uint32_t lr,std::array<uint64_t,8> args) {
        if(live_)return live_->enter(pc,lr,args);
#if CORE_CAPTURE_MODE
        return capture_->enter(pc,lr,args);
#else
        return {};
#endif
    }
    void capture_leave(const capture::Call& call,uint32_t result) {
        if(live_)live_->leave(call,result);
#if CORE_CAPTURE_MODE
        else capture_->leave(call,result);
#endif
    }
    void capture_lock(uint32_t header,uint32_t address,uint32_t size) {
        if(live_)live_->lock(header,address,size);
#if CORE_CAPTURE_MODE
        else capture_->lock(header,address,size);
#endif
    }
    uint32_t create(uint32_t adapter, uint32_t mode, uint32_t reserved, uint32_t flags, uint32_t parameters, uint32_t output);
    void reset(uint32_t device, uint32_t parameters);
    void clear(uint32_t device, uint32_t rectangle_count, uint32_t rectangles, uint32_t flags, uint32_t color, uint64_t depth, uint32_t stencil);
    void present(uint32_t device);
    void shader_created(uint32_t object);
    void texture_created(uint32_t object);
    void draw_up(uint32_t device, uint32_t primitive, uint32_t count, uint32_t data, uint32_t stride);
    void draw_vertices(uint32_t device, uint32_t primitive, uint32_t start, uint32_t count);
    void draw_indexed(uint32_t device, uint32_t primitive, int32_t base_vertex, uint32_t start, uint32_t count);
    void insert_callback(uint32_t device, uint32_t type, uint32_t routine, uint32_t argument);
    std::vector<std::pair<uint32_t,uint32_t>> take_callbacks();
    uint32_t discard_commands(uint32_t device);
    bool created() const { return created_; }
    bool renders() const { return backend_.renders(); }
    uint32_t logical_width() const { return backend_.logical_width(); }
    // W3: the layout word of the next draw from the guest return-address chain at the draw call (r1 = caller's stack).
    void classify_draw(uint32_t stack,uint32_t up_count=0,uint32_t up_data=0,uint32_t up_stride=0);
    void pso_archive(std::string_view name) {backend_.pso_archive(name);}
    bool pso_loadgate_enabled() const {return backend_.pso_loadgate_enabled();}
    void pso_loadgate_constructed(live::LoadGateGuest guest) {backend_.pso_loadgate_constructed(guest);}
    bool pso_loadgate(live::LoadGateGuest guest) {return backend_.pso_loadgate(guest);}
    void live_resolve(std::array<uint32_t,8> args,uint64_t depth,uint32_t s92,uint32_t s100) {live_->resolve(args,depth,s92,s100);}
#if CORE_CAPTURE_MODE
    capture::Capture& capture() { return *capture_; }
#endif
private:
    GuestMemory& memory_;
    GraphicsBackend& backend_;
#if CORE_CAPTURE_MODE
    std::unique_ptr<capture::Capture> capture_;
#endif
    std::unique_ptr<live::Recorder> live_;
    bool created_ = false;
    uint32_t site_lr_ = 0;
    void probe_view(const char* operation); // CORE_WIDE_PROBE=1 diagnostics (W1 step 0)
    bool backdrop_frame_ = false; // a wrapped menu backdrop was drawn this frame (W3)
    // B3: native-target draws this frame placed by the menu layout, and those that were not (a frame is presented
    // whole only when every native draw in it was placed).
    uint32_t menu_placed_ = 0, menu_unplaced_ = 0;
    bool menu_full_ = false;  // this frame drew a backdrop or 3D across the whole frame (fades do not count)
    bool menu_solo_ = false;  // this frame drew a `solo` element (a movie): 16:9 screen with black bars
    bool camera_wide();  // the current 3D camera is wider than 16:9 (cached per frame)
    bool camera_wide_ = true, camera_wide_valid_ = false;
    std::mutex callback_mutex_;
    std::vector<std::pair<uint32_t,uint32_t>> callbacks_;
};
}
