// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "guest_device.h"
#include "capture_dirty.h"
#include "shaders/container.h"
#include <future>

// Shared by the production, cost and diagnostic fixtures.
inline void capture_thread_fixture() {
    using namespace core::capture;
    auto check=[](bool ok,const char* why){if(!ok)throw std::runtime_error(why);};
    GuestMemory memory;constexpr uint32_t device=0x71600000,surface=0x71700000,header=0x10000000;
    memory.commit(device,0x6000);memory.commit(surface,4096);memory.commit(header,4096);
    auto set=[&](uint32_t address,uint32_t v){v=__builtin_bswap32(v);memory.write(address,&v,4);capture_dirty_word(memory,device,address);};
    set(device+0x3148,surface);set(device+0x35BC,1280);set(device+0x35C0,720);
    const auto physical=memory.allocate_physical(4096);
    struct Backend final:core::GraphicsBackend {void create(uint32_t,uint32_t) override {} void present() override {}} backend;
    core::GuestDevice service(memory,backend);auto& capture=service.capture();
    // Factories and a completed writer before the first producer must not claim ownership.
    std::vector<uint8_t> shader(196);
    auto word=[&](size_t at,uint32_t v){sfr::shaders::store_be32(shader,at,v);};
    for(auto [at,v]:{std::pair{0u,0x102a1101u},{4u,160u},{8u,36u},{16u,80u},{24u,36u},{40u,36u},{64u,1u},{72u,1u},{80u,32u},{84u,28u},{88u,28u},{160u,0x12001u},{164u,0x2000u},{172u,31u<<20},{176u,(57u<<16)|0xa88u},{180u,3u},{184u,0xf803eu},{192u,0xe0000000u}})word(at,v);
    memory.write(header+512,shader.data(),shader.size());
    auto factory=capture.enter(0x824ED770,0x82223344,{header+512});
    std::vector<uint8_t> zero(shader.size());memory.write(header+512,zero.data(),zero.size());capture.leave(factory,header+32);set(device+12872,header+32);
    capture.leave(capture.enter(0x824F0F18,0,{4096}),header);
    for(uint32_t slot=0;slot<96;++slot){set(device+0x480+slot*8,(physical-0xE0000000u+0x1000)|3);set(device+0x484+slot*8,4096|2);}
    auto write=[&](uint8_t byte,bool begin=true) {
        if(begin)capture.lock(header,physical,4096);
        std::vector<uint8_t> data(4096,byte);memory.write(physical,data.data(),data.size());
        set(header,0x100);auto unlock=capture.enter(0x824F0B68,0x82224444,{header});set(header,0);capture.leave(unlock,0);
    };
    write(0x31);
    std::promise<void> claimed,work_ready,second_drawn,writer_ready,finished_frame,rejected;
    auto ready=work_ready.get_future(),writer=writer_ready.get_future(),resume=rejected.get_future();
    std::exception_ptr error;
    std::jthread producer([&] {
        try {
            capture.draw(device,4,0,3,0,false);const auto first=capture.last_packet().draw;
            check(first.header.sequence==1,"device constructed on another thread must capture its first draw");
            auto vertices=capture.registry().find(first.vertex_set_id.value);c::VertexSet v;std::memcpy(&v,vertices->bytes.data(),sizeof(v));
            check(v.fetches.count!=0,"thread fixture must consume the physical vertex writer");
            c::VertexFetch fetch;std::memcpy(&fetch,vertices->bytes.data()+v.fetches.offset,sizeof(fetch));
            c::ResourceVersion old;std::memcpy(&old,capture.registry().find(fetch.version.value)->bytes.data(),sizeof(old));
            std::array roots{vertices};auto retained=capture.registry().lease(roots);
            capture.lock(header,physical,4096); // The foreign thread completes this owner-started writer.
            claimed.set_value();ready.wait();capture.site(0x824F56E8,0x82225555);
            capture.draw(device,4,0,3,0,false);const auto second=capture.last_packet().draw;
            check(second.header.sequence==2 && second.constants_id.value!=first.constants_id.value,"foreign notifications must preserve draw-time constant capture");
            check(second.header.guest_pc==0x824F56E8 && second.header.guest_lr==0x82225555,"queued observers must preserve the producer's call site");
            auto constants=capture.registry().find(second.constants_id.value);c::ConstantBlock cb;std::memcpy(&cb,constants->bytes.data(),sizeof(cb));
            check(cb.raw_writes.count==1,"foreign raw constants must be captured");
            c::RawConstantWrite raw;std::memcpy(&raw,constants->bytes.data()+cb.raw_writes.offset,sizeof(raw));
            check(capture.registry().find(raw.bytes.value)->bytes.back()==std::byte{0x22},"foreign raw constants own entry bytes before source reuse");
            check(retained->block(old.bytes.value,c::BlockKind::byte_blob).back()==std::byte{0x31},"foreign overwrite must preserve retained writer bytes");
            vertices=capture.registry().find(second.vertex_set_id.value);std::memcpy(&v,vertices->bytes.data(),sizeof(v));std::memcpy(&fetch,vertices->bytes.data()+v.fetches.offset,sizeof(fetch));
            c::ResourceVersion current;std::memcpy(&current,capture.registry().find(fetch.version.value)->bytes.data(),sizeof(current));
            std::array current_roots{vertices};auto current_lease=capture.registry().lease(current_roots);
#if CORE_CAPTURE_MODE == 3
            check(current_lease->block(current.bytes.value,c::BlockKind::byte_blob).back()==std::byte{0x42} && capture.contract_violations()==1,"diagnostic verification detects the unhooked write after queued Unlock");
#else
            check(current_lease->block(current.bytes.value,c::BlockKind::byte_blob).back()==std::byte{0x41},"production reuses the synchronized completion snapshot until the next frame poll");
#endif
            second_drawn.set_value();writer.wait();
            auto unlock=capture.enter(0x824F0B68,0,{header});set(header,0);capture.leave(unlock,0);
            capture.end_frame(device);
            check(capture.last_packet().end_frame.header.kind==c::PacketKind::end_frame && !capture.failures(),"foreign callback and writer handoff must complete without capture failure");
            finished_frame.set_value();resume.wait();
            capture.end_frame(device);check(capture.failures()==1,"second producer must invalidate and count the affected frame");
            capture.draw(device,4,0,3,0,false);
            c::StateBlock recovered;std::memcpy(&recovered,capture.registry().find(capture.last_packet().draw.state_id.value)->bytes.data(),sizeof(recovered));
            check(recovered.vertex_program.value!=0,"factory handoff during a failed frame must survive recovery");
            capture.end_frame(device);
            check(capture.last_packet().end_frame.header.sequence==5,"owner must recover after the rejected producer frame");
        } catch(...) {error=std::current_exception();try{claimed.set_value();}catch(...){}try{second_drawn.set_value();}catch(...){}try{finished_frame.set_value();}catch(...){}}
    });
    claimed.get_future().wait();
    write(0x41,false);memory.base()[physical+4095]=0x42;
    set(device+1920,1);capture.leave(capture.enter(0x824EB758,0,{device}),0);
    std::array<std::byte,64> raw;raw.fill(std::byte{0x22});memory.write(header+2048,raw.data(),raw.size());
    capture.leave(capture.enter(0x82508890,0,{device,UINT64_C(1)<<63,0x4000,header+2048}),0);
    raw.fill(std::byte{0x33});memory.write(header+2048,raw.data(),raw.size());
    capture.site(0x824F8AD8,0x82226666);capture.callback(1,0x82223344,7);
    work_ready.set_value();second_drawn.get_future().wait();
    capture.lock(header,physical,4096);set(header,0x100);writer_ready.set_value();
    finished_frame.get_future().wait();
    capture.draw(device,4,0,3,0,false);capture.end_frame(device);
    capture.leave(factory,header+64);set(device+12872,header+64);
    rejected.set_value();producer.join();
    if(error)std::rethrow_exception(error);
    capture.report_summary();capture.report_summary();
    Capture idle(memory); // No producer at all must still report zero capture at destruction.
}
