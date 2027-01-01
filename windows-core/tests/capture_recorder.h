// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "capture/capture.h"
#include "capture_dirty.h"
#include "capture_r1c.h"
#include "capture_r1d.h"
#include "diagnostics.h"
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <io.h>
#include <stdexcept>
#include <Windows.h>

inline void capture_recorder_fixture() {
    r1c::fixture();
    r1d::fixture();
    using namespace core::capture;
    static_assert(!std::is_constructible_v<Decoder,GuestMemory&>);
    auto check=[](bool ok,const char* why){if(!ok)throw std::runtime_error(why);};
    GuestMemory memory;constexpr uint32_t device=0x71600000;
    memory.commit(device,0x6000);Recorder recorder(memory);std::array<std::byte,device_size> decoded{};
    auto replay=[&] {
        for(const auto& c:recorder.stream.commands)if(c.type==Op::device) {
            const auto input=recorder.stream.payload(c);std::copy(input.begin(),input.end(),decoded.begin()+c.address);
        }
        recorder.stream.reset();
    };
    {
        Recorder live(memory,true);live.stream.push(Op::raw);
#if CORE_CAPTURE_MODE >= 2
        check(live.stream.append_ms==0 && live.stream.volume[size_t(Category::control)].commands==0,"live production disables cost profiling");
#endif
    }
    recorder.device(device,0,0);replay();
    for(auto offset:{1920u,6016u,1152u,1896u,10112u,10271u,10272u,10564u,10420u,10776u,10832u,10596u,11992u,12612u,12824u}) {
        memory.base()[device+offset]=0x51;capture_dirty_word(memory,device,device+(offset&~3u));
    }
    const auto guest=load_masks(std::as_bytes(std::span(memory.base()+device,40)));
    recorder.device(device,0x824F52D0,0x82223344);replay();
    check(load_masks(std::as_bytes(std::span(memory.base()+device,40)))==Masks{},"clear masks only after emitting owned slices");
    recorder.reader_enter(device);
    check(load_masks(std::as_bytes(std::span(memory.base()+device,40)))==guest,"reader sees the accumulated original guest masks");
    recorder.reader_enter(device);recorder.reader_leave(device);recorder.reader_leave(device);
    for(auto offset:{1920,6016,1152,1896,10112,10271,10272,10564,10420,10776,10832,10596,11992,12612,12824})
        check(decoded[offset]==std::byte{0x51},"all segmented dirty slices decode without guest reads");
    recorder.device(device,0,0);
    check(recorder.stream.commands.empty(),"unchanged reader exits do not invalidate recorder segments");replay();
    // A W reader can re-set an already-set bit and clear it before returning.
    auto masks=[&]{return load_masks(std::as_bytes(std::span(memory.base()+device,40)));};
    auto put_masks=[&](const Masks& v){store_masks(std::as_writable_bytes(std::span(memory.base()+device,40)),v);};
    recorder.reader_enter(device);
    memory.base()[device+1920]=0x62;capture_dirty_word(memory,device,device+1920);
    auto out=masks();out[0]=0;put_masks(out);recorder.reader_leave(device);
    recorder.device(device,0,0);
    check(recorder.stream.commands.size()==1 && recorder.stream.commands[0].length==64,"same-bit setter followed by guest clear copies only its changed 64-byte chunk");replay();
    check(decoded[1920]==std::byte{0x62},"same-bit setter survives a W-reader flush");
    recorder.reader_enter(device);check(masks()[0]==0,"saved recorder bits never undo a real guest clear");recorder.reader_leave(device);
    // A fresh bit saved on entry must survive a clear without leaking back into the next guest view.
    memory.base()[device+1984]=0x63;capture_dirty_word(memory,device,device+1984);
    recorder.reader_enter(device);out=masks();out[0]=0;put_masks(out);recorder.reader_leave(device);
    recorder.reader_enter(device);check(masks()[0]==0,"pending saved bits stay host-side across consecutive W readers");recorder.reader_leave(device);
    recorder.device(device,0,0);replay();check(decoded[1984]==std::byte{0x63},"saved fresh bits survive clearing readers");
    // These three W bodies interleave setters, nested readers and host-replaced draws.
    for(auto pc:{0x827918B0u,0x827AAA98u,0x827AD510u}) {
        check(mask_reader(pc),"interleaved rendering body is protected");
        recorder.reader_enter(device);recorder.reader_enter(device);
        memory.base()[device+1920]++;capture_dirty_word(memory,device,device+1920);const auto guest_before=masks();
        recorder.device(device,pc,0);check(masks()==guest_before,"nested host draw leaves the active guest view exact");replay();
        const auto first=decoded[1920];memory.base()[device+1920]++;capture_dirty_word(memory,device,device+1920);
        recorder.device(device,pc,0);replay();check(decoded[1920]!=first,"nested same-bit setter is visible at the next host draw");
        recorder.reader_leave(device);recorder.reader_leave(device);recorder.device(device,0,0);
        check(recorder.stream.commands.empty(),"reader exits do not replay bits already consumed by nested host draws");replay();
    }
    recorder.reader_enter(device);memory.base()[device+2048]=0x64;capture_dirty_word(memory,device,device+2048);
    out=masks();out[0]=0;put_masks(out);recorder.reader_leave(device);recorder.device(device,0,0);replay();
    check(decoded[2048]==std::byte{0x64},"bounded reader comparison covers a newly-set then cleared bit absent at entry");
    for(unsigned slot=0;slot<5;++slot)memory.base()[device+1152+24*slot+7]=uint8_t(slot+1);
    recorder.device(device,0,0);replay();
    for(unsigned slot=0;slot<5;++slot)check(decoded[1152+24*slot+7]==std::byte(slot+1),"hybrid fetch slots work without +24 bits");
    check(!recorder.total_dirty_misses && !recorder.guest_view_mismatch,"diagnostic oracle and guest views cover dirty, reader and hybrid fixtures");
    RecordedMemory input;const std::array owned{std::byte{0x61},std::byte{0x62}};input.bytes(0x1000,owned);std::array<std::byte,2> copy{};input.read(0x1000,copy.data(),2);
    check(copy==owned && !input.decoder_guest_reads,"decoder uses owned input without a guest mapping");
    bool rejected=false;try{input.read(0x2000,copy.data(),2);}catch(const std::runtime_error&){rejected=true;}
    check(rejected,"missing decoder input fails instead of consulting guest memory");
    Stream prefix,event;prefix.push(Op::mapping,0,1);event.push(Op::bytes,0x1000,0,owned,Category::writer);prefix.append(event);
    check(prefix.commands.size()==2 && std::equal(prefix.payload(prefix.commands[1]).begin(),prefix.payload(prefix.commands[1]).end(),owned.begin()),"mailbox append preserves payload offsets and owned bytes");
#if CORE_CAPTURE_MODE >= 2
    check(prefix.volume[size_t(Category::writer)].bytes==sizeof(Command)+owned.size() && prefix.volume[size_t(Category::writer)].commands==1 &&
          prefix.volume[size_t(Category::inputs)].commands==1,"mailbox append retains disjoint category accounting");
#endif
    // The slice fixture above writes sentinel bytes into pointers; start the draw fixture with a clean device.
    std::memset(memory.base()+device,0,device_size);
    constexpr uint32_t header=0x10000000,index_header=header+128;memory.commit(header,4096);
    const auto physical=memory.allocate_physical(4096);
    auto set=[&](uint32_t a,uint32_t v){v=__builtin_bswap32(v);memory.write(a,&v,4);capture_dirty_word(memory,device,a);};
    set(header,0x100);set(header+20,0x00010003);set(header+24,0xFFFF0000);
    std::memset(memory.base()+physical+128,0x55,256);Capture capture(memory);
    const auto outer=capture.enter(0x824F0B68,0,{header,physical-0xE0000000u+0x1000});
    set(header,0);set(header+20,0xFFFF0000);capture.leave(outer,0);
    set(index_header+24,physical+128);set(device+12612,index_header);capture.draw(device,4,0,8,0,true);
    check(!capture.failures() && capture.last_packet().draw.index_binding_id.value,"fallback writer draw publishes an index binding before inspection");
    c::IndexBinding binding;auto index=capture.registry().find(capture.last_packet().draw.index_binding_id.value);std::memcpy(&binding,index->bytes.data(),sizeof(binding));
    c::ResourceVersion version;auto block=capture.registry().find(binding.version.value);std::memcpy(&version,block->bytes.data(),sizeof(version));
    std::array roots{block};const auto lease=capture.registry().lease(roots);
    check(lease->block(version.bytes.value,c::BlockKind::byte_blob)[sizeof(c::ByteBlob)+128]==std::byte{0x55},"untracked outer Unlock owns its saved interval using the physical backing view");
    check(!capture.failures() && !capture.decoder_guest_reads(),"fallback writer decode remains pure");

    constexpr uint32_t surface=0x71700000;memory.commit(surface,4096);set(device+12616,surface);
    Capture spanning(memory);spanning.draw(device,4,0,8,0,false);
    spanning.lock(header,physical+128,16);spanning.registry(); // Decode the Lock before a mapping change.
    const auto unrelated=memory.allocate_physical(4096);spanning.end_frame(device); // Collection must keep the active writer.
    check(!spanning.failures(),"mapping change and collection complete while a writer is active");
    std::memset(memory.base()+physical+128,0x66,16);set(header,0x100);
    std::exception_ptr foreign_error;
    std::jthread foreign([&]{try{auto call=spanning.enter(0x824F0B68,0x8253E6FC,{header});set(header,0);spanning.leave(call,0);}catch(...){foreign_error=std::current_exception();}});
    foreign.join();if(foreign_error)std::rethrow_exception(foreign_error);
    spanning.draw(device,4,0,8,0,true);
    check(!spanning.failures() && !spanning.decoder_guest_reads(),"foreign Unlock after a mapping change and frame collection retains its decoded Lock resource");
    auto inspect=[&](Capture& c,std::byte expected) {
        auto b=c.registry().find(c.last_packet().draw.index_binding_id.value);c::IndexBinding i;std::memcpy(&i,b->bytes.data(),sizeof(i));
        auto v=c.registry().find(i.version.value);c::ResourceVersion r;std::memcpy(&r,v->bytes.data(),sizeof(r));
        std::array roots{v};check(c.registry().lease(roots)->block(r.bytes.value,c::BlockKind::byte_blob)[sizeof(c::ByteBlob)+128]==expected,"Unlock completion retains its owned range bytes");
    };
    inspect(spanning,std::byte{0x66});spanning.end_frame(device);check(memory.free_physical(unrelated),"free unrelated mapping fixture");

    Capture skipped(memory);skipped.draw(device,4,0,8,0,true);skipped.failure();
    skipped.lock(header,physical+128,128);skipped.end_frame(device); // This Lock is deliberately skipped by the failed decoder.
    std::memset(memory.base()+physical+128,0x67,128);set(header,0x100);set(header+20,0x00010002);set(header+24,0xFFFF0000);
    const auto recovery=skipped.enter(0x824F0B68,0x8253E6FC,{header,physical-0xE0000000u+0x1000});set(header,0);set(header+20,0xFFFF0000);skipped.leave(recovery,0);
    skipped.draw(device,4,0,8,0,true);inspect(skipped,std::byte{0x67});
    check(skipped.failures()==1 && !skipped.decoder_guest_reads(),"Unlock reconstructs a Lock skipped in a failed frame without a second failure");skipped.end_frame(device);

    Capture active(memory);active.lock(header+256,physical+128,16);
    DWORD protection=0,ignored=0;check(VirtualProtect(memory.base()+physical,4096,PAGE_NOACCESS,&protection)!=0,"protect active writer input");
    bool denied=false;try{active.draw(device,4,0,8,0,true);}catch(const std::runtime_error&){denied=true;}
    check(VirtualProtect(memory.base()+physical,4096,protection,&ignored)!=0,"restore active writer input");
    check(denied || active.failures()==1,"active writer is rejected before the recorder reads protected bytes");

}

inline void capture_recorder_retention_fixture() {
    using namespace core::capture;
    auto check=[](bool ok,const char* why){if(!ok)throw std::runtime_error(why);};
    // Drain asynchronous diagnostics before redirecting and before restoring stderr, including on failure.
    struct Quiet {
        int saved;
        Quiet() {
            core::flush_diagnostics();saved=_dup(_fileno(stderr));
            if(saved<0)throw std::runtime_error("save retention fixture stderr");
            const auto sink=_open("NUL",_O_WRONLY);
            const bool redirected=sink>=0 && _dup2(sink,_fileno(stderr))==0;
            if(sink>=0)_close(sink);
            if(!redirected){_close(saved);throw std::runtime_error("quiet retention fixture stderr");}
        }
        ~Quiet() {
            core::flush_diagnostics();const auto restored=_dup2(saved,_fileno(stderr));_close(saved);
            if(restored!=0)std::abort();
        }
    } quiet;
    GuestMemory memory;constexpr uint32_t device=0x71600000,header=0x10000000,surface=0x71700000;
    memory.commit(device,0x6000);memory.commit(header,4096);memory.commit(surface,4096);
    auto set=[&](uint32_t a,uint32_t v){v=__builtin_bswap32(v);memory.write(a,&v,4);capture_dirty_word(memory,device,a);};
    const auto address=memory.allocate_physical(4096);set(header+24,address);set(header+128,address);set(device+12612,header);set(device+12616,surface);
    Capture capture(memory);capture.registry()=Registry(2u<<20);capture.leave(capture.enter(0x827FBF08,0,{header,4096}),0);
    std::array<core::m6::LeasePtr,3> held;uint64_t flat=0;
    for(unsigned frame=0;frame<20000;++frame) {
        set(header,0x100);capture.leave(capture.enter(0x827FBF38,0,{header+128,32}),0);
        std::memset(memory.base()+address,int(frame%3),32); // A -> B -> A and wrap/reuse are all owned at finish.
        const auto finish=capture.enter(0x827FBFB8,0,{});set(header,0);capture.leave(finish,0);
        set(device+1920,frame);capture.draw(device,4,0,16,0,true);
        const auto draw=capture.last_packet().draw;
        std::array roots{capture.registry().find(draw.index_binding_id.value),capture.registry().find(draw.constants_id.value)};
        held[frame%held.size()]=capture.registry().lease(roots);capture.end_frame(device);
        check(!capture.failures() && !capture.decoder_guest_reads(),"20k recorder frames have no failure or decoder guest read");
        if(frame==512)flat=capture.registry().live_bytes();
        if(frame>512)check(capture.registry().live_bytes()<=flat+16384,"resource versions, constants and delayed leases stay flat over 20k frames");
    }
}
