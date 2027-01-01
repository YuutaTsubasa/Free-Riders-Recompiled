// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "capture/capture.h"
#include "capture/timing.h"
#include <cmath>

namespace r1c {
using namespace core::capture;
inline void check(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
// R1b's bit-by-bit mask planner, per-slice pushes and eager reader prefilter.
template<class Emit> void old_slices(const Masks& dirty,Emit emit) {
    auto runs=[&](uint64_t mask,unsigned low,unsigned high,uint32_t base,uint32_t unit,Category category) {
        for(unsigned i=0;i<=high-low;) {
            if(!(mask&(UINT64_C(1)<<(high-i)))){++i;continue;}
            const auto first=i++;while(i<=high-low && (mask&(UINT64_C(1)<<(high-i))))++i;
            emit(base+unit*first,unit*(i-first),category);
        }
    };
    for(unsigned stage=0;stage<2;++stage)runs(dirty[stage],0,63,stage?6016:1920,64,Category::constants);
    runs(dirty[3],0,31,1152,24,Category::fetch);
    for(auto [low,high,base]:{std::array{0u,11u,10548u},std::array{12u,16u,10528u},std::array{21u,41u,10444u},std::array{42u,57u,10368u}})runs(dirty[2],low,high,base,4,Category::render);
    if(dirty[2]&(UINT64_C(1)<<19))emit(11992,4,Category::render);
    if(dirty[4]&(UINT64_C(1)<<56))emit(10112,160,Category::bools);
    runs(dirty[4],0,37,10680,4,Category::render);runs(dirty[4],38,45,10832,4,Category::render);
    runs(dirty[4],49,54,10272,16,Category::render);runs(dirty[3],34,54,10596,4,Category::render);
}
struct OldDevice {
    MaskView masks;
    std::array<std::byte,device_size> shadow{};
    std::array<bool,(device_size+63)/64> changed{},covered{};
    Stream stream;
    OldDevice(){Masks all;all.fill(UINT64_MAX);old_slices(all,[&](uint32_t at,uint32_t n,Category){for(auto i=at/64;i<=(at+n-1)/64;++i)covered[i]=true;});}
    void compare(std::span<const std::byte> input) {
        for(size_t i=0;i<covered.size();++i)if(covered[i] && std::memcmp(input.data()+64*i,shadow.data()+64*i,64))changed[i]=true;
    }
    void enter(std::span<std::byte> input){auto m=load_masks(input);masks.enter(m);store_masks(input,m);}
    void leave(std::span<std::byte> input){auto m=load_masks(input);masks.leave(m);store_masks(input,m);compare(input);}
    void draw(uint32_t address,std::span<std::byte> input) {
        auto m=load_masks(input);if(!masks.readers.empty())compare(input);const auto dirty=masks.draw(m);
        auto emit=[&](uint32_t at,uint32_t n,Category category){stream.push(Op::device,at,address,input.subspan(at,n),category);std::memcpy(shadow.data()+at,input.data()+at,n);};
        old_slices(dirty,emit);
        for(size_t i=0;i<changed.size();++i)if(changed[i] && std::memcmp(input.data()+64*i,shadow.data()+64*i,64))emit(uint32_t(64*i),64,Category::reader_update);
        for(auto [at,n]:{std::pair{12612,4},std::pair{12616,20},std::pair{12824,24},std::pair{12852,16},std::pair{12868,8},std::pair{12636,64},std::pair{12704,16},std::pair{12720,104},std::pair{10436,8},std::pair{10942,2},std::pair{12024,36},std::pair{13756,24},std::pair{13808,4}})
            if(std::memcmp(input.data()+at,shadow.data()+at,n))emit(at,n,Category::step6);
        for(unsigned slot=0;slot<5;++slot)if(std::memcmp(input.data()+1152+24*slot,shadow.data()+1152+24*slot,24))emit(1152+24*slot,24,Category::hybrid);
        changed={};store_masks(input,m);
    }
};
inline void same(const Stream& old,const Stream& now) {
    check(old.commands.size()==now.commands.size() && old.data==now.data,"R1b/R1c command count and payload identity");
    check(old.commands.empty() || !std::memcmp(old.commands.data(),now.commands.data(),old.commands.size()*sizeof(Command)),"R1b/R1c command byte identity");
#if CORE_CAPTURE_MODE >= 2
    for(size_t i=0;i<old.volume.size();++i)check(old.volume[i].bytes==now.volume[i].bytes && old.volume[i].commands==now.volume[i].commands,"R1b/R1c category identity");
#endif
}
inline void device_equivalence() {
    GuestMemory memory;constexpr uint32_t address=0x71600000;memory.commit(address,0x6000);
    Recorder recorder(memory);recorder.device(address,0,0);recorder.stream.reset();OldDevice old;
    std::array<std::byte,device_size> previous{};auto input=std::as_writable_bytes(std::span(memory.base()+address,device_size));
    auto draw=[&] {
        old.draw(address,previous);recorder.device(address,0,0);same(old.stream,recorder.stream);
        check(load_masks(input)==load_masks(previous),"R1b/R1c exact physical guest masks");
        check(old.shadow==recorder.devices.at(address).shadow,"R1b/R1c decoded device output identity");
        old.stream.reset();recorder.stream.reset();
    };
    uint64_t random=0x319e3a1175849f01;
    for(unsigned iteration=0;iteration<480;++iteration) {
        Masks masks{};
        if(iteration<320)masks[iteration/64]=UINT64_C(1)<<(iteration%64);
        else if(iteration==320)masks.fill(UINT64_MAX);
        else for(auto& m:masks){random^=random<<13;random^=random>>7;random^=random<<17;m=random;}
        old_slices(masks,[&](uint32_t at,uint32_t n,Category){std::fill_n(input.begin()+at,n,std::byte(iteration&255));std::copy_n(input.begin()+at,n,previous.begin()+at);});
        store_masks(input,masks);store_masks(previous,masks);draw();
    }
    auto enter=[&]{old.enter(previous);recorder.reader_enter(address);check(load_masks(input)==load_masks(previous),"R1b/R1c reader-entry guest identity");};
    auto leave=[&]{old.leave(previous);recorder.reader_leave(address);check(load_masks(input)==load_masks(previous),"R1b/R1c reader-exit guest identity");};
    for(unsigned iteration=0;iteration<48;++iteration) {
        enter();enter();
        const auto at=1920+64*(iteration%64);input[at]^=std::byte{0x53};previous[at]=input[at];
        // Include absent-entry bits cleared before exit, and a nested draw followed by a same-bit setter.
        store_masks(input,Masks{});store_masks(previous,Masks{});
        if(iteration%2){draw();input[at]^=std::byte{0x19};previous[at]=input[at];}
        leave();leave();enter();leave();draw();draw();
    }
    check(!recorder.total_dirty_misses && !recorder.guest_view_mismatch,"deferred reader equivalence stays complete and guest-exact");
}
inline void stream_equivalence() {
    std::array<std::byte,device_size> input{};for(size_t i=0;i<input.size();++i)input[i]=std::byte(i&255);
    const std::array slices{DeviceSlice{1920,4096,Category::constants},DeviceSlice{6016,64,Category::constants},DeviceSlice{1152,72,Category::fetch},DeviceSlice{10528,20,Category::render}};
    Stream old,now;old.push(Op::mapping,0,3);now.push(Op::mapping,0,3);
    for(auto s:slices)old.push(Op::device,s.offset,0x71600000,std::span(input).subspan(s.offset,s.length),s.category);
    now.device(0x71600000,input,slices);same(old,now);
    const auto commands=now.commands.data();const auto bytes=now.data.data();now.reset();now.device(0x71600000,input,slices);
    check(commands==now.commands.data() && bytes==now.data.data(),"device batch reuses preallocated command and payload arrays");
    Stream pooled,reference,event;
    for(unsigned i=0;i<64;++i){event.reset();event.push(Op::bytes,0x1000+i,0,std::span(input).first(i),Category::writer);pooled.append(event);reference.push(Op::bytes,0x1000+i,0,std::span(input).first(i),Category::writer);}
    same(reference,pooled);
    Stream copied,uninitialized;
    for(size_t i=0;i<size_t(Category::count);++i) {
        const auto bytes=std::span(input).first(64+i);copied.push(Op::bytes,uint32_t(i),5,bytes,Category(i));
        auto dest=uninitialized.push_uninitialized(Op::bytes,uint32_t(i),5,uint32_t(bytes.size()),Category(i));std::copy(bytes.begin(),bytes.end(),dest.begin());
    }
    same(copied,uninitialized);
}
inline void polling_and_physical() {
    GuestMemory memory;const auto first=memory.allocate_physical(4096),gap=memory.allocate_physical(4096),last=memory.allocate_physical(4096);
    Recorder recorder(memory);recorder.sync_mapping();recorder.physical(first,0);recorder.stream.reset();
    const auto empty_queries=memory.capture_watch_queries();recorder.poll();
    check(memory.capture_watch_queries()==empty_queries,"zero-length physical consumption tracks no pages");
    recorder.physical(first,16);recorder.physical(last,16);recorder.stream.reset();
    recorder.poll();const auto queries=memory.capture_watch_queries();
    memory.base()[first]=0x31;memory.base()[gap]=0x32;memory.base()[last]=0x33;
    check(recorder.poll()==2 && memory.capture_watch_queries()==queries+1,"disjoint allocations share one reservation query and count only tracked dirty pages");
    recorder.physical(first,16);recorder.physical(last,16);
    for(const auto& c:recorder.stream.commands)if(c.type==Op::bytes)check(recorder.stream.payload(c).front()==std::byte(c.address==first?0x31:0x33),"batched epochs preserve each physical snapshot");
    recorder.physical(gap,16);check(recorder.poll()==1,"previously untracked gap writes survive a batched reset until first consumption");
    const auto life=memory.physical_lifetime(first,16);check(memory.free_physical(first) && memory.allocate_physical(4096)==first,"physical cache same-address reuse");
    memory.base()[first]=0x47;recorder.stream.reset();recorder.sync_mapping();recorder.physical(first,16);
    check(memory.physical_lifetime(first,16).generation!=life.generation,"reuse assigns a new generation");
    bool found=false;for(const auto& c:recorder.stream.commands)if(c.type==Op::bytes && c.address==first){found=true;check(recorder.stream.payload(c).front()==std::byte{0x47},"flat physical cache never returns a freed generation");}
    check(found,"reused physical allocation establishes a new owned baseline");
    std::vector<std::byte> snapshot;memory.snapshot_physical(first,16,memory.physical_lifetime(first,16).generation,snapshot);const auto data=snapshot.data();
    memory.snapshot_physical(first,16,memory.physical_lifetime(first,16).generation,snapshot);check(snapshot.data()==data,"physical snapshots retain capacity");
    bool stale=false;try{memory.snapshot_physical(first,16,life.generation,snapshot);}catch(const std::runtime_error&){stale=true;}
    check(stale,"reusable physical snapshot still rejects stale generations");
}
inline void large_frame() {
    GuestMemory memory;constexpr uint32_t device=0x71600000,surface=0x71700000,up=0x10000000;
    memory.commit(device,0x6000);memory.commit(surface,4096);memory.commit(up,1u<<20);
    auto set=[&](uint32_t at,uint32_t v){v=__builtin_bswap32(v);memory.write(device+at,&v,4);};
    set(12616,surface);Capture capture(memory);
    for(unsigned i=0;i<40;++i) {
        capture.draw(device,4,0,65536,0,false,up,16,true);
        check(capture.last_packet().draw.header.sequence==i+1 && !capture.failures(),"more than 32 MiB of decoded batches fit one frame without growing the arena limit");
    }
    const auto physical=memory.allocate_physical(1u<<20);
    for(unsigned i=0;i<40;++i) {
        capture.lock(up,physical,1u<<20);
        auto depth=__builtin_bswap32(0x100u);memory.write(up,&depth,4);
        const auto call=capture.enter(0x824F0B68,0,{up});depth=0;memory.write(up,&depth,4);capture.leave(call,0);
        check(!capture.failures(),"owner writer bursts beyond 32 MiB flush without waiting for a draw");
    }
    capture.end_frame(device);
    check(!capture.failures() && !capture.decoder_guest_reads(),"recycled batches preserve frame output and decoder purity");
}
inline void shader_wrap_validation() {
    GuestMemory memory;constexpr uint32_t device=0x71600000;memory.commit(device,0x6000);Capture capture(memory);capture.draw(device,4,0,3,0,false);
    bool rejected=false;Call call;
    try{call=capture.enter(0x824ED770,0,{UINT64_C(0xFFFFFFFFFFFFFFFC)});}
    catch(const std::runtime_error&){rejected=true;}
    if constexpr(CORE_CAPTURE_MODE==3)check(rejected && !capture.failures(),"a genuinely wrapped 32-bit shader pointer still throws in diagnostic mode");
    else check(!rejected && !call.pc && capture.failures()==1,"a genuinely wrapped 32-bit shader pointer still counts one production failure");
}
inline void timing() {
#if CORE_CAPTURE_MODE >= 2
    double dispatch=0,child=0,wall=0,total=0;
    {StageTimer root{dispatch,&wall,&total};{StageTimer nested{child};}}
    check(std::abs(wall-dispatch-child)<1e-9 && wall==total,"decode envelope and exclusive phases use identical clock boundaries on tiny batches");
    try{StageTimer root{dispatch,&wall,&total};throw std::runtime_error("timing unwind");}catch(const std::runtime_error&){}
    check(StageTimer::active==nullptr && std::abs(wall-dispatch-child)<1e-9,"rejected batches retain exact attribution and restore the parent timer");
#endif
}
inline void fixture(){device_equivalence();stream_equivalence();polling_and_physical();large_frame();shader_wrap_validation();timing();}
}
