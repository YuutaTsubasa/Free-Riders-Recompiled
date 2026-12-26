// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "capture/capture.h"
#include "capture_hot_path.h"
#include <bit>

namespace r1d {
using namespace core::capture;
inline void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
inline void fixture() {
    {
        GuestMemory memory;memory.commit(0x1000,12288);memory.base()[0x2000]=1;
        memory.capture_track(0x1000,1);memory.capture_track(0x3000,1);memory.capture_end_frame();
        GuestMemory::CaptureStamp a,b;memory.capture_changed(a,0x2000,1);memory.capture_changed(b,0x2000,1);
        check(memory.capture_end_frame()==1 && memory.capture_changed(a,0x2000,1) &&
              memory.capture_changed(b,0x2000,1),"newly tracked gap write advances both observers after their baselines");
        check(!memory.capture_end_frame() && !memory.capture_changed(a,0x2000,1),"promoted epochs do not repeat");
    }
    {
        GuestMemory memory;constexpr uint32_t device=0x71600000;memory.commit(device,0x6000);
        Recorder recorder(memory);recorder.device(device,0,0);recorder.stream.reset();
        auto input=std::as_writable_bytes(std::span(memory.base()+device,device_size));
        recorder.reader_enter(device,0x82503C78);recorder.reader_leave(device);
        check(!recorder.devices.at(device).reader_segments,"unchanged mask-only reader skips every compare segment");
        recorder.reader_enter(device,0x82503C78);Masks changed{};changed[2]=UINT64_C(1)<<19;store_masks(input,changed);
        recorder.reader_leave(device);
        const auto selected=recorder.devices.at(device).reader_segments;
        check(selected && std::has_single_bit(unsigned(selected)),"one changed render mask selects only its contiguous segment");
        recorder.device(device,0,0);recorder.stream.reset();
        recorder.reader_enter(device);input[2048]=std::byte{0x64};
        changed={};changed[0]=UINT64_C(1)<<61;store_masks(input,changed);store_masks(input,Masks{});
        recorder.reader_leave(device);recorder.device(device,0,0);
        check(recorder.devices.at(device).shadow[2048]==std::byte{0x64} && !recorder.total_dirty_misses,
              "opaque W fallback preserves an absent bit set and cleared entirely between boundaries");
        bool denied=false;try{recorder.copy(UINT32_MAX-1,4);}catch(const std::runtime_error&){denied=true;}
        check(denied,"copy still rejects guest address wrap");
        denied=false;try{recorder.device(0x10000000,0,0);}catch(const std::runtime_error&){denied=true;}
        check(denied,"device validation still rejects unmapped inputs");
#if CORE_CAPTURE_MODE == 3
        Recorder oracle(memory);oracle.device(device,0,0);oracle.stream.reset();
        oracle.reader_enter(device,0x82503C78);input[6016]^=std::byte{1};oracle.reader_leave(device);oracle.device(device,0,0);
        check(oracle.total_dirty_misses==1,"full diagnostic oracle detects a change outside the selected mask segments");
#endif
    }
#if CORE_CAPTURE_MODE >= 2
    {
        ShaderUse use;use.bind({memexport_keys.front(),sfr::shaders::ShaderType::vertex,{5}});
        check(use.memexport,"memexport classification follows the known VS key across specialization");
        for(auto frame:{1u,2u,2u,3u,4u})use.draw(frame);
        check(use.counts(1,3)==std::pair<uint64_t,uint64_t>{3,2},"shader race window uses the harness's exclusive first and inclusive last frame");
        check(use.counts(0,4)==std::pair<uint64_t,uint64_t>{5,0} && use.counts(0,0).second==5,"zero-based and absent windows classify every draw");
        use.bind({memexport_keys.front(),sfr::shaders::ShaderType::pixel,{1}});check(!use.memexport,"pixel hash alone never matches the VS memexport list");
    }
    {
        GuestMemory memory;constexpr uint32_t device=0x71600000,source=0x10000000,vs=source+512,ps=source+1024,surface=0x71700000;
        memory.commit(device,0x6000);memory.commit(source,4096);memory.commit(surface,4096);
        auto set=[&](uint32_t at,uint32_t value){value=__builtin_bswap32(value);memory.write(at,&value,4);capture_dirty_word(memory,device,at);};
        Capture capture(memory);set(device+12616,surface);
        for(bool vertex:{true,false}) {
            const auto raw=capture_shader(vertex);memory.write(source,raw.data(),raw.size());
            capture.leave(capture.enter(vertex?0x824ED770:0x824ED588,0,{source}),vertex?vs:ps);
        }
        set(device+12872,vs);set(device+12868,ps);
        capture.draw(device,4,0,3,0,false);capture.end_frame(device);
        capture.draw(device,4,0,3,0,false);capture.draw(device,4,0,3,0,false);
        set(device+10556,8);capture.draw(device,4,0,3,0,false);capture.end_frame(device);
        set(device+10556,0);capture.draw(device,4,0,3,0,false);capture.end_frame(device);
        capture.leave(capture.enter(0x824F1F50,0,{vs}),0);capture.leave(capture.enter(0x824F1F50,0,{ps}),0);
        check(!capture.failures() && !capture.decoder_guest_reads(),"shader-use accounting preserves draws, Release and decoder purity");
        capture.probe_window(1,2);capture.report_summary();capture.report_summary();
    }
#endif
}
}
