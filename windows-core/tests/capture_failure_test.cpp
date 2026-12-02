// SPDX-License-Identifier: GPL-3.0-or-later
#include "capture/capture.h"
#include "capture_threads.h"
#include "capture_hot_path.h"
#include "capture_probe.h"
#include "capture_recorder.h"
#include <iostream>

using namespace core::capture;
namespace {
void check(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
void set(GuestMemory& memory,uint32_t address,uint32_t value){value=__builtin_bswap32(value);memory.write(address,&value,4);capture_dirty_word(memory,0x71600000,address);}
}
int main() try {
    static_assert(CORE_CAPTURE_MODE==1 || CORE_CAPTURE_MODE==2);
    capture_recorder_fixture();capture_recorder_retention_fixture();
    capture_probe_fixture();
    capture_thread_fixture();
    capture_hot_path_fixture();
    GuestMemory memory;constexpr uint32_t device=0x71600000,surface=0x71700000,header=0x10000000;
    memory.commit(device,0x6000);memory.commit(surface,4096);memory.commit(header,4096);
    set(memory,device+0x3148,surface);set(memory,device+0x35BC,1280);set(memory,device+0x35C0,720);
    const auto physical=memory.allocate_physical(4096);set(memory,header,0x80000000);set(memory,header+24,physical);set(memory,device+12612,header);
    Capture capture(memory);
    std::array<std::byte,0x6000> original;memory.read(device,original.data(),original.size());
    capture.registry()=Registry(1024);
    capture.draw(device,4,0,3,0,false);
    check(capture.failures()==1 && !capture.consumer().replayable(),"capacity failure must be counted and refuse replay");
    capture.end_frame(device);
    capture.registry()=Registry();
    capture.draw(device,4,0,3,0,false);
    check(capture.last_packet().draw.header.logical_frame_id==2 && capture.last_packet().draw.header.sequence==1,"capture resumes after a failed frame without an order failure");
    capture.end_frame(device);
    capture.resolve(device,{device,7},0,0,0);
    check(capture.failures()==2,"unknown Resolve layout must continue in nonstrict modes");capture.end_frame(device);
    capture.lock(header,0,64);
    check(capture.failures()==3,"writer lifetime failure must continue");capture.end_frame(device);
    const auto call=capture.enter(0x824ED770,0,{0});
    check(!call.pc && capture.failures()==4,"shader capture failure returns an empty observer token");capture.leave(call,header);capture.end_frame(device);
    std::array<std::byte,0x6000> after;memory.read(device,after.data(),after.size());
    check(after==original,"capture failures must preserve guest shadow bytes");
    // Own the largest tested span before measuring reuse; new exterior bytes legitimately need storage.
    capture.draw(device,4,0,256,0,true);capture.end_frame(device);
    uint64_t flat_bytes=0,flat_blocks=0;
    for(uint32_t frame=0;frame<256;++frame) {
        // Vary the observed index range while retaining the same physical allocation.
        capture.draw(device,4,0,1+frame,0,true);
        const auto first=capture.last_packet().draw;
        capture.draw(device,4,0,1+frame,0,true);
        const auto second=capture.last_packet().draw;
        check(first.state_id.value==second.state_id.value && first.bindings_id.value==second.bindings_id.value && first.vertex_set_id.value==second.vertex_set_id.value,"unchanged draw metadata reuses owned definitions");
        check(capture.failures()==4,"steady indexed traffic must not fail");capture.end_frame(device);
        if(frame==4){flat_bytes=capture.registry().live_bytes();flat_blocks=capture.registry().live_blocks();}
        if(frame>4)check(capture.registry().live_bytes()==flat_bytes && capture.registry().live_blocks()==flat_blocks,"fetch ranges must not accumulate owning resources");
    }
    // A bound target and thousands of constant notifications do not allocate per draw.
    capture.draw(device,4,0,3,0,false);
    const auto steady=capture.registry().created_blocks();
    const auto sequence=capture.last_packet().draw.header.sequence;
    for(uint32_t draw=0;draw<850;++draw) {
        for(uint32_t event=0;event<11;++event)capture.leave(capture.enter(0x824EB758,0,{device}),0);
        capture.draw(device,4,0,3,0,false);
    }
    check(capture.registry().created_blocks()==steady,"850 stable draws with a bound target create no blocks");
    check(capture.last_packet().draw.header.sequence==sequence+850,"all 850 draws are captured");
    check(capture.failures()==4,"steady target/constant traffic must capture every draw");capture.end_frame(device);
    // Register once, fail frame N, allocate/finish in N+1 without repeating registration.
    set(memory,header+24,physical);set(memory,header+128,physical);
    capture.leave(capture.enter(0x827FBF08,0,{header,4096}),0);
    capture.failure();capture.end_frame(device);
    const auto failures=capture.failures();
    set(memory,header,0x100);
    capture.leave(capture.enter(0x827FBF38,0,{header+128,32}),0);
    auto finish=capture.enter(0x827FBFB8,0,{});set(memory,header,0);capture.leave(finish,0);
    capture.draw(device,4,0,3,0,false);
    check(capture.failures()==failures,"failed frame must not poison the registered ring");capture.end_frame(device);
    check(memory.free_physical(physical),"free fixture allocation");capture.end_frame(device);
    check(capture.registry().live_blocks()<flat_blocks,"frame reclamation drops freed allocation definitions; live arena siblings may retain storage");
    std::cout<<"S2 nonstrict capture failure and allocation-range tests passed\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
