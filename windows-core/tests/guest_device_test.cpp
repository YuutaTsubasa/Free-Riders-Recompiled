// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime.h"
#include "guest_device.h"
#include <array>
#include <bit>
#include <stdexcept>
#include <string_view>
#include <thread>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)

class RecordingBackend final : public core::NullBackend {
public:
    bool recording=false;
    core::live::Clear last_clear;
    std::vector<core::live::Rect> rectangles;
    uint32_t clear_calls=0, resized_width=0, resized_height=0, shown_width=0, shown_height=0;
    bool renders() const override { return recording; }
    void resize(uint32_t width,uint32_t height) override { resized_width=width;resized_height=height; }
    void clear(const core::live::Clear& clear) override {
        last_clear=clear; rectangles.assign(clear.rectangles.begin(),clear.rectangles.end());
        last_clear.rectangles=rectangles; ++clear_calls;
    }
    void shown_area(uint32_t width,uint32_t height) override { shown_width=width;shown_height=height; }
};

static void test_live_thread_owner(GuestMemory& source) {
    using D=core::GuestDevice;
    enum class First { present,draw,clear,reset,ring };
    for(auto first:{First::present,First::draw,First::clear,First::reset,First::ring}) {
        GuestMemory memory;
        memory.commit(0x82AD0000,0x2000);memory.write(0x82AD0000,source.base()+0x82AD0000,0x2000);
        memory.commit(0x1000,4096);memory.write(0x1800,source.base()+0x1800,31*4);
        RecordingBackend backend;backend.recording=true;
        D device(memory,backend);
        auto on_thread=[&](auto action) {
            std::exception_ptr error;
            std::thread thread([&] {
                GuestThreadState state;state.memory=&memory;guest_thread=&state;
                try{action();}catch(...){error=std::current_exception();}
                guest_thread=nullptr;
            });thread.join();
            if(error)std::rethrow_exception(error);
        };
        const auto physical=memory.allocate_physical(4096);
        on_thread([&] {
            CHECK(device.create(0,1,0,0,0x1800,0x1900)==0);
            core::store(0x1c00+24,physical,4);
            device.capture_leave(device.capture_enter(0x824F0F18,0,{4096}),0x1c00);
            on_thread([&] {
                switch(first) {
                case First::present:device.present(D::address);break;
                case First::draw:device.draw_up(D::address,4,3,0x1000,12);break;
                case First::clear:device.clear(D::address,0,0,1,0,0,0);break;
                case First::reset:device.reset(D::address,0x1800);break;
                case First::ring:device.capture_leave(device.capture_enter(0x827FBF08,0,{0x1c00,4096}),0);break;
                }
                const auto clear_calls=backend.clear_calls,shown_width=backend.shown_width,shown_height=backend.shown_height;
                on_thread([&] {
                    auto rejects=[](auto action,const char* why) {
                        bool rejected=false;
                        try{action();}catch(const std::runtime_error& e){CHECK(std::string_view(e.what())==why);rejected=true;}
                        CHECK(rejected);
                    };
                    rejects([&]{device.present(D::address);},"live Present on foreign thread");
                    rejects([&]{device.clear(D::address,0,0,1,0,0,0);},"live clear on foreign thread");
                    rejects([&]{device.reset(D::address,0x1800);},"live reset on foreign thread");
                    rejects([&]{device.draw_up(D::address,4,3,0x1000,12);},"live draw on foreign thread");
                    for(auto pc:{0x827FBF08u,0x827FBF38u,0x827FBFB8u})
                        rejects([&]{device.capture_enter(pc,0,{});},"live ring observer on foreign thread");
                });
                CHECK(backend.clear_calls==clear_calls && backend.shown_width==shown_width && backend.shown_height==shown_height);
                device.clear(D::address,0,0,1,0,0,0);device.reset(D::address,0x1800);device.present(D::address);
            });
        });
        CHECK(memory.free_physical(physical));
    }
}

// Synthetic metadata isolates the copied table layout from the original game image.
void test_guest_device(GuestMemory& memory) {
    memory.commit(0x82AD0000,0x2000);
    for (uint32_t i=0;i<101;++i) {
        core::store(0x82AD0A60+i*12,i+0x100,4);
        core::store(0x82AD0A64+i*12,0x824E6A40,4);
    }
    const std::array<std::array<uint32_t,3>,11> blend{{
        {0x3C,0x824E6A40,0},{0x40,0x824E6DD0,0},{0x48,0x824E6B60,1},{0x4C,0x824E6BF0,0},
        {0x50,0x824E6AD0,0},{0x54,0x824E6CF0,1},{0x58,0x824E6D60,0},{0x5C,0x824E6C80,0},
        {0x17C,0x824E8228,0},{0x180,0x824E80D0,2},{0x184,0x824E8100,2}}};
    for (auto row:blend) {
        core::store(0x82AD0A64+row[0]*3,row[1],4);
        core::store(0x82AD0A68+row[0]*3,row[2],4);
    }
    const std::array<uint32_t,20> sampler{
        0x824E89C0,0x824E8A10,0x824E8A60,0x824E8950,0x824E83F0,0x824E8248,0x824E8590,0x824E87B0,
        0x824E8850,0x824E8690,0x824E84F0,0x824E8348,0x824E85E8,0x824E88D0,0x824E8AB0,0x824E8708,
        0x824E8B08,0x824E8B60,0x824E8BB8,0x824E8C10};
    for (uint32_t i=0;i<sampler.size();++i) {
        core::store(0x82AD0F20+i*12,0x200+i,4);
        core::store(0x82AD0F24+i*12,sampler[i],4);
        core::store(0x82AD0F28+i*12,i==6 ? 2 : i==9 || i==19 ? 1 : i==13 ? 13 : 0,4);
    }
    const std::array<uint32_t,31> parameters{
        1280,720,0x18280186,1,0,0,1,0,0,1,0x1A220197,0,0,1,0,0,0x28280106,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0};
    for (uint32_t i=0;i<parameters.size();++i) core::store(0x1800+i*4,parameters[i],4);
    RecordingBackend backend;
    core::GuestDevice device(memory,backend);
    using D=core::GuestDevice;
    auto rejects=[&](auto action) {
        bool rejected=false;
        try { action(); } catch (const std::runtime_error&) { rejected=true; }
        CHECK(rejected);
    };
    rejects([&] { device.create(0,2,0,0,0x1800,0x1900); });
    rejects([&] { device.create(0,1,0,0,0x1801,0x1900); });
    CHECK(!device.created() && !memory.is_committed(D::address,D::size));
    CHECK(device.create(0,1,0,0,0x1800,0x1900)==0);
    CHECK(device.created() && core::load(0x1900,4)==D::address);
    for (uint32_t i=0;i<5;++i) CHECK(core::load(D::address+i*8,8)==UINT64_MAX);
    CHECK(core::load(D::address+48,4)==D::scratch-4);
    CHECK(core::load(D::address+52,4)==D::scratch+D::scratch_size-4);
    CHECK(core::load(D::address+56,4)==D::scratch+D::scratch_size-D::scratch_margin);
    CHECK(!memory.is_committed(D::scratch+D::scratch_size,4));
    for (uint32_t i=0;i<101;++i) {
        CHECK(core::load(D::address+0x40+i*4,4)==core::load(0x82AD0A64+i*12,4));
        CHECK(core::load(D::address+0x224+i*4,4)==0x100+i);
    }
    for (uint32_t i=0;i<20;++i) {
        CHECK(core::load(D::address+0x1D4+i*4,4)==sampler[i]);
        CHECK(core::load(D::address+0x3B8+i*4,4)==0x200+i);
    }
    CHECK(core::load(D::address+0x2EF8,4)==0x10001);
    CHECK(core::load(D::address+0x2EFC,4)==0x240000);
    for (uint32_t offset:{0x295Cu,0x2938u,0x2958u,0x2960u}) CHECK(core::load(D::address+offset,4)==0x10001);
    for (uint32_t i=0;i<26;++i) {
        CHECK(core::load(D::address+0x48C+i*24,4)==0x1000000);
        CHECK(core::load(D::address+0x490+i*24,4)==0);
        CHECK(core::load(D::address+0x2F44+i,1)==1);
        CHECK(core::load(D::address+0x2F92+i,1)==0);
        CHECK(core::load(D::address+0x2F5E+i,1)==0);
        CHECK(core::load(D::address+0x2F78+i,1)==13);
    }
    CHECK(core::load(D::address+0x3148,4)==D::color && core::load(D::address+0x3158,4)==D::depth);
    CHECK(core::load(D::address+0x3ABC,4)==D::depth && core::load(D::address+0x3AC0,4)==D::presentation);
    CHECK(core::load(D::address+0x3AC4,4)==D::color && core::load(D::address+0x550C,4)==60);
    const std::array<float,6> viewport{0,0,1280,720,0,1};
    for (uint32_t i=0;i<6;++i) CHECK(core::load(D::address+0x3218+i*4,4)==std::bit_cast<uint32_t>(viewport[i]));
    for (uint32_t handle:{D::color,D::depth,D::presentation}) {
        CHECK(core::load(handle,4)==0 && core::load(handle+4,4)==1 && core::load(handle+24,4)==0);
    }
    auto surface_size=[&](uint32_t width,uint32_t height) {
        for (uint32_t handle:{D::color,D::depth}) {
            const auto packed=uint32_t(core::load(handle+36,4));
            CHECK(((packed>>18)&0x3FFF)+1==width && ((packed>>3)&0x7FFF)+1==height);
        }
        CHECK(core::load(D::presentation+36,4)==0);
    };
    surface_size(1280,720);
    rejects([&] { device.create(0,1,0,0,0x1800,0x1900); });
    device.reset(D::address,0x1800);
    for (uint32_t i=0;i<31;++i) {
        const uint32_t wanted=i==0 ? 880 : i==1 ? 640 : i==4 ? 2 : i==13 ? 0 : parameters[i]^1;
        core::store(0x1800+i*4,wanted,4);
        if (i==0 || i==1 || i==4 || i==13) {
            device.reset(D::address,0x1800);
            CHECK(core::load(D::address+0x35BC+i*4,4)==wanted);
            surface_size(i==0?wanted:1280,i==1?wanted:720);
            core::store(0x1800+i*4,parameters[i],4);
            device.reset(D::address,0x1800);
            surface_size(1280,720);
        } else {
            core::store(0x1800,800,4);
            rejects([&] { device.reset(D::address,0x1800); });
            CHECK(core::load(D::address+0x35BC,4)==1280 && core::load(D::address+0x35BC+i*4,4)==parameters[i]);
            surface_size(1280,720);
            core::store(0x1800,1280,4);
            core::store(0x1800+i*4,parameters[i],4);
        }
    }
    for (uint32_t bad:{0u,8193u}) {
        core::store(0x1800,bad,4);
        rejects([&] { device.reset(D::address,0x1800); });
        CHECK(core::load(D::address+0x35BC,4)==1280);
        surface_size(1280,720);
    }
    core::store(0x1800,1280,4);
    rejects([&] { device.reset(0,0x1800); });
    CHECK(backend.resized_width==1280 && backend.resized_height==720);
    backend.recording=true;
    device.clear(D::address,0,0,0x3F,0x12345678,0x3fe0000000000001ull,0x9a);
    CHECK(backend.last_clear.flags==0x31 && backend.last_clear.color==0x12345678 && backend.last_clear.stencil==0x9a);
    CHECK(backend.last_clear.native_targets==0x31 && !backend.last_clear.foreign_targets);
    CHECK(backend.last_clear.depth==0.5f && backend.last_clear.clip.right==1280 && backend.last_clear.clip.bottom==720);
    const std::array<float,4> clipped_viewport{10.75f,-2.75f,100.8f,50.1f};
    for (uint32_t i=0;i<4;++i) core::store(D::address+0x3218+i*4,std::bit_cast<uint32_t>(clipped_viewport[i]),4);
    core::store(D::address+0x2F00,1,4);
    const std::array<int32_t,4> scissor{20,5,80,30}, rectangle{-4,6,90,25};
    for (uint32_t i=0;i<4;++i) {
        core::store(D::address+0x3234+i*4,uint32_t(scissor[i]),4);
        core::store(0x1e00+i*4,uint32_t(rectangle[i]),4);
    }
    device.clear(D::address,1,0x1e00,1,0xFF204080,0,0);
    CHECK(backend.last_clear.clip.left==20 && backend.last_clear.clip.top==5 && backend.last_clear.clip.right==80 && backend.last_clear.clip.bottom==30);
    CHECK(backend.rectangles.size()==1 && backend.rectangles[0].left==-4 && backend.rectangles[0].bottom==25);
    core::store(0x1e00,123,4); CHECK(backend.rectangles[0].left==-4);
    const auto clear_calls=backend.clear_calls;
    device.clear(D::address,0,0xFFFFFFFF,0x3F,0x12345678,0x3fe0000000000001ull,0x9a);
    CHECK(backend.clear_calls==clear_calls);
    backend.recording=false;
    for (uint32_t i=0;i<6;++i) core::store(D::address+0x3218+i*4,std::bit_cast<uint32_t>(viewport[i]),4);
    core::store(D::address+0x2F00,0,4);
    core::store(D::address+0x3234,0,4); core::store(D::address+0x3238,0,4);
    core::store(D::address+0x323C,65535,4); core::store(D::address+0x3240,65535,4);
    rejects([&] { device.clear(0,0,0,0x3F,0x12345678,0x3fe0000000000001ull,0x9a); });
    rejects([&] { device.clear(D::address,0,0,0x40,0x12345678,0x3fe0000000000001ull,0x9a); });
    rejects([&] { device.clear(D::address,1,0xFFFFF000,0x3F,0x12345678,0x3fe0000000000001ull,0x9a); });
    rejects([&] { device.clear(D::address,4097,0x1000,0x3F,0x12345678,0x3fe0000000000001ull,0x9a); });
    // Guest render targets (other slots, other surfaces) clear when their header is committed.
    core::store(D::address+0x314C,D::color,4);
    device.clear(D::address,0,0,2,0x12345678,0x3fe0000000000001ull,0x9a);
    core::store(D::address+0x314C,0xFFFFF000,4);
    rejects([&] { device.clear(D::address,0,0,2,0x12345678,0x3fe0000000000001ull,0x9a); });
    core::store(D::address+0x314C,0,4);
    backend.recording=true;
    core::store(D::address+0x314C,D::depth,4);
    core::store(D::address+0x3158,D::color,4);
    device.clear(D::address,0,0,0x33,0xFF204080,0,0);
    CHECK(backend.last_clear.flags==1 && backend.last_clear.native_targets==1 && backend.last_clear.foreign_targets==0x32);
    CHECK(backend.last_clear.color==0xFF204080);
    core::store(D::address+0x3148,D::depth,4);
    device.clear(D::address,0,0,0x33,0xFFFF0000,0,0);
    CHECK(!backend.last_clear.flags && !backend.last_clear.native_targets && backend.last_clear.foreign_targets==0x33);
    core::store(D::address+0x3148,D::color,4);
    core::store(D::address+0x314C,D::color,4);
    device.clear(D::address,0,0,3,0xFF000000,0,0);
    CHECK(backend.last_clear.flags==1 && backend.last_clear.native_targets==3 && !backend.last_clear.foreign_targets);
    core::store(D::address+0x314C,0,4);
    backend.recording=false;
    core::store(D::address+0x3158,D::color,4); device.clear(D::address,0,0,0x30,0x12345678,0x3fe0000000000001ull,0x9a);
    core::store(D::address+0x3158,0xFFFFF000,4); rejects([&] { device.clear(D::address,0,0,0x30,0x12345678,0x3fe0000000000001ull,0x9a); });
    core::store(D::address+0x3158,D::depth,4);
    const auto before_null_clear=backend.clear_calls;
    core::store(D::address+0x3218,0x7FC00000,4);
    device.clear(D::address,0,0,1,0xFF000000,0,0);
    CHECK(backend.clear_calls==before_null_clear);
    core::store(D::address+0x3218,0,4);
    const auto physical=memory.allocate_physical(4096);
    auto* previous_device=guest_thread->device; guest_thread->device=&device;
    core::resource_coherency(0x1c00,physical+64,128);
#if CORE_CAPTURE_MODE
    core::store(0x1c00,0x100,4);
    auto unlock=device.capture().enter(0x824F0B68,0,{0x1c00});
    core::store(0x1c00,0,4);device.capture().leave(unlock,0);
#endif
    core::shader_created(0); CHECK(!backend.shaders);
    core::shader_created(0x1c00); CHECK(backend.shaders==1);
    core::texture_created(-1,0xfffffff0); CHECK(!backend.textures);
    core::store(0x1c10,0x1c00,4); core::texture_created(0,0x1c10); CHECK(backend.textures==1);
    core::store(0x1c10,0,4); core::texture_created(0,0x1c10); CHECK(backend.textures==1);
    rejects([&] { core::texture_created(0,0xfffffff0); });
    rejects([&] { core::resource_coherency(0x1c01,physical,64); });
    rejects([&] { core::resource_coherency(0x1c00,physical,0); });
    rejects([&] { core::resource_coherency(0x1c00,physical+4095,2); });
    core::load_reserved(0x1000,4);
    rejects([&] { core::resource_coherency(0x1c00,physical,64); });
    guest_thread->reservation.valid=false; guest_thread->device=previous_device;
    rejects([&] { device.present(0); });
    core::store(D::address+0x3AC0,0,4);
    rejects([&] { device.present(D::address); });
    core::store(D::address+0x3AC0,D::presentation,4);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    // Only the reference backend can prove that no write occurred via page versions.
    const auto viewport_before=memory.capture_write_versions(D::address+0x3218,24);
#endif
    rejects([&] { device.draw_up(0,6,2,0x1000,32); });
    rejects([&] { device.draw_up(D::address,6,2,0xfffffff0,32); });
    rejects([&] { device.draw_up(D::address,6,UINT32_MAX,0x1000,UINT32_MAX); });
    rejects([&] { device.draw_up(D::address,6,2,0x60000000,32); });
    device.draw_up(D::address,6,2,0x1000,32);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    CHECK(!memory.written_since(viewport_before));
#endif
    rejects([&] { device.draw_vertices(0,6,0,1); });
    core::store(D::address+0x778,(physical-0xE0000000+0x1000)|3,4);
    core::store(D::address+0x77C,256|2,4);
    core::store(D::address+12704,8,1);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    const auto stream_before=memory.capture_write_versions(D::address,D::size);
#endif
    device.draw_vertices(D::address,6,2,4);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    CHECK(!memory.written_since(stream_before));
#endif
    rejects([&] { device.draw_vertices(D::address,6,UINT32_MAX,1); });
    rejects([&] { device.draw_vertices(D::address,6,0,9); });
    core::store(D::address+0x778,(physical-0xE0000000+0x1000)|2,4);
    rejects([&] { device.draw_vertices(D::address,6,0,1); });
    core::store(D::address+0x778,(physical-0xE0000000+0x1000)|3,4);
    core::store(D::address+0x77C,256|1,4);
    rejects([&] { device.draw_vertices(D::address,6,0,1); });
    core::store(D::address+0x778,0x10000003,4);
    core::store(D::address+0x77C,256|2,4);
    rejects([&] { device.draw_vertices(D::address,6,0,1); });
    core::store(D::address+0x778,(physical-0xE0000000+0x1000)|3,4);
    core::store(D::address+0x77C,0x200002,4); core::store(D::address+12704,1,1);
    rejects([&] { device.draw_vertices(D::address,6,0,0x40001); });
    core::store(D::address+12704,0,1);
    device.draw_vertices(D::address,6,UINT32_MAX,UINT32_MAX);
    core::store(D::address+0x77C,256|2,4); core::store(D::address+12704,8,1);
    core::store(D::address+12612,0x1b00,4); core::store(0x1b00,0,4);
    core::store(0x1b18,physical+512,4); core::store(physical+512,UINT64_MAX,8);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    const auto indexed_before=memory.capture_write_versions(D::address,D::size);
#endif
    device.draw_indexed(D::address,6,-3,1,3);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    CHECK(!memory.written_since(indexed_before));
#endif
    rejects([&] { device.draw_indexed(0,6,-3,0,1); });
    rejects([&] { device.draw_indexed(D::address,6,-3,0,0); });
    rejects([&] { device.draw_indexed(D::address,6,-3,0,0x40001); });
    rejects([&] { device.draw_indexed(D::address,6,-3,UINT32_MAX,1); });
    core::store(D::address+12612,0,4); rejects([&] { device.draw_indexed(D::address,6,-3,0,1); });
    core::store(D::address+12612,0x60000000,4); rejects([&] { device.draw_indexed(D::address,6,-3,0,1); });
    core::store(D::address+12612,0x1b00,4);
    core::store(0x1b18,physical+4094,4); rejects([&] { device.draw_indexed(D::address,6,-3,0,2); });
    core::store(0x1b18,0,4); rejects([&] { device.draw_indexed(D::address,6,-3,0,1); });
    core::store(0x1b18,physical-0xE0000000+0x1000+512,4); core::store(0x1b00,0x80000000,4);
    device.draw_indexed(D::address,6,-3,2,2);
    core::store(D::address+0x77C,256|1,4); rejects([&] { device.draw_indexed(D::address,6,-3,0,1); });
    core::store(D::address+0x77C,0x200002,4); rejects([&] { device.draw_indexed(D::address,6,-3,0,1); });
    core::store(D::address+0x77C,256|2,4); core::store(D::address+12704,0,1);
    device.draw_indexed(D::address,6,-3,0,1);
    guest_thread->device=&device;
    PPCContext indexed{}; indexed.r3.u64=D::address; indexed.r4.u64=6; indexed.r5.u64=UINT32_MAX;
    indexed.r6.u64=0; indexed.r7.u64=3; indexed.lr=0x12345678;
    sub_824F56E8(indexed,memory.base());
    CHECK(indexed.r3.u32==D::address && indexed.r5.u32==UINT32_MAX && indexed.lr==0x12345678);
    guest_thread->device=previous_device;
    rejects([&] { device.discard_commands(0); });
    for (uint32_t bad:{D::scratch-8,D::scratch+1,D::scratch+D::scratch_size}) {
        core::store(D::address+48,bad,4);
        rejects([&] { device.discard_commands(D::address); });
        CHECK(core::load(D::address+48,4)==bad);
    }
    for (uint32_t valid:{D::scratch-4,D::scratch+D::scratch_size-4}) {
        core::store(D::address+48,valid,4); core::store(D::scratch,0x12345678,4);
        CHECK(device.discard_commands(D::address)==D::scratch-4);
        CHECK(core::load(D::address+48,4)==D::scratch-4 && core::load(D::scratch,4)==0x12345678);
        CHECK(core::load(D::address+56,4)==D::scratch+D::scratch_size-D::scratch_margin);
    }
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    const auto present_before=memory.capture_write_versions(D::address+0x3218,24);
#endif
    rejects([&] { device.insert_callback(0,2,0x829337A8,11); });
    rejects([&] { device.insert_callback(D::address,2,0,11); });
    rejects([&] { device.insert_callback(D::address,2,1,11); });
    device.insert_callback(D::address,2,0x829337A8,11);
    device.insert_callback(D::address,2,0x829337A8,22);
    const auto pending=device.take_callbacks();
    CHECK(pending.size()==2 && pending[0].first==0x829337A8 && pending[0].second==11 && pending[1].second==22);
    CHECK(device.take_callbacks().empty());
    backend.recording=true;
    guest_thread->device=&device;
    PPCContext callback_ctx{};
    callback_ctx.r3.u64=D::address; callback_ctx.r4.u64=2;
    callback_ctx.r5.u64=0x829337A8; callback_ctx.r6.u64=0x1234; callback_ctx.lr=0x5678;
    sub_824F8AD8(callback_ctx,memory.base());
    sub_824E65A0(callback_ctx,memory.base());
    CHECK(backend.shown_width==1280 && backend.shown_height==720);
    CHECK(callback_ctx.r3.u32==D::address && callback_ctx.r4.u64==2 && callback_ctx.lr==0x5678);
    callback_ctx.r5.u64=0x80000000;
    sub_824F8AD8(callback_ctx,memory.base());
    rejects([&] { sub_824E65A0(callback_ctx,memory.base()); });
    CHECK(callback_ctx.r3.u32==D::address && callback_ctx.lr==0x5678 && device.take_callbacks().empty());
    guest_thread->device=previous_device;
    backend.recording=false;
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    CHECK(!memory.written_since(present_before));
#endif
    CHECK(backend.frames==2 && backend.resolves==2 && backend.shaders==1 && backend.draws==7 && backend.textures==1);
    const auto samples=backend.frame_ms_.size();
    backend.freeze_statistics();
    backend.present();
    CHECK(backend.frames==2 && backend.resolves==2 && backend.frame_ms_.size()==samples);
    test_live_thread_owner(memory);
}
