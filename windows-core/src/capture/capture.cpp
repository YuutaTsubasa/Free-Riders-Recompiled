// SPDX-License-Identifier: GPL-3.0-or-later
#include "capture.h"
#include "timing.h"
#include <Windows.h>
#include <algorithm>
#include <bit>
#include <cassert>

namespace core::capture {
namespace {
void need(bool ok,const char* why) {if(!ok)throw std::runtime_error(why);}
using namespace payload;
Stream& event_stream() {thread_local Stream stream;stream.reset();return stream;}
template<class T> T value(std::span<const std::byte> bytes) {need(bytes.size()>=sizeof(T),"short recorder command");T result;std::memcpy(&result,bytes.data(),sizeof(T));return result;}
uint32_t span_word(std::span<const std::byte> bytes,uint32_t offset) {uint32_t n;std::memcpy(&n,bytes.data()+offset,4);return __builtin_bswap32(n);}
uint32_t physical_address(uint32_t v) {if(v>=0xE0000000u)return v;const auto a=UINT64_C(0xDFFFF000)+(v&0x1FFFFFFFu);need(a<=UINT32_MAX,"capture physical view overflows");return uint32_t(a);}
}
struct Capture::Timer {
    Capture& c;size_t commands,bytes;
#if CORE_CAPTURE_MODE >= 2
    std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();
    double decoded;
#endif
    explicit Timer(Capture& c):c(c),commands(c.recorder_.stream.commands.size()),bytes(c.recorder_.stream.data.size())
#if CORE_CAPTURE_MODE >= 2
        ,decoded(c.decoder_.decode_ms)
#endif
    {c.recycle();commands=c.recorder_.stream.commands.size();bytes=c.recorder_.stream.data.size();}
    ~Timer() {
        c.recorder_.account(commands,bytes);
#if CORE_CAPTURE_MODE >= 2
        const auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        const auto spent=std::max(0.0,elapsed-(c.decoder_.decode_ms-decoded));
        c.decoder_.record_ms+=spent;c.decoder_.total_record_ms+=spent;
#endif
        c.decoder_.record_bytes=c.recorder_.bytes;c.decoder_.record_commands=c.recorder_.commands;
        c.decoder_.total_record_bytes=c.recorder_.total_bytes;c.decoder_.total_record_commands=c.recorder_.total_commands;
#if CORE_CAPTURE_MODE >= 2
        c.decoder_.record_volume=c.recorder_.stream.volume;c.decoder_.total_record_volume=c.recorder_.total_volume;
        c.decoder_.command_append_ms=c.recorder_.stream.append_ms;
#endif
        c.decoder_.dirty_misses=c.recorder_.dirty_misses;c.decoder_.total_dirty_misses=c.recorder_.total_dirty_misses;
    }
};
struct Capture::ObserverTimer {
#if CORE_CAPTURE_MODE >= 2
    Capture& c;std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();
    inline static thread_local unsigned depth=0;
    bool outer=depth++==0,owner;
    double decoded=0,recorded=0;
    explicit ObserverTimer(Capture& c):c(c),owner(c.owner()) {if(owner){decoded=c.decoder_.decode_ms;recorded=c.decoder_.record_ms;}}
    ~ObserverTimer(){
        if(outer){const auto elapsed=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
            if(owner)c.observer_record_ms_.fetch_add(std::max(0.0,elapsed-(c.decoder_.decode_ms-decoded)-(c.decoder_.record_ms-recorded)),std::memory_order_relaxed);else c.decoder_.worker_wall_.fetch_add(elapsed,std::memory_order_relaxed);}
        --depth;
    }
#else
    explicit ObserverTimer(Capture&) {}
#endif
};
void Capture::failure(const char* why) noexcept {
    decoder_.failure(why);
    if(owner()) {try{std::lock_guard guard(mutex_);recorder_.invalidate();ring_ranges_.clear();writers_.clear();}catch(...) {}}
}
Capture::~Capture() {report_summary();}
Registry& Capture::registry() {
    if(owner()){Timer timer(*this);drain();decode();}return decoder_.registry();
}
uint32_t Capture::word(uint32_t a) {need(recorder_.memory.is_committed(a,4),"unmapped recorder word");uint32_t n;recorder_.memory.read(a,&n,4);return __builtin_bswap32(n);}
void Capture::error() {
    if(owner())consumed_=recorder_.stream.commands.size();
#if CORE_CAPTURE_MODE == 3
    throw;
#else
    try {throw;}catch(const std::exception& e){failure(e.what());}catch(...){failure("recorder exception");}
#endif
}
void Capture::queue(Stream&& event) {
    {std::lock_guard guard(mutex_);queue_locked(std::move(event));}
    flush();
}
void Capture::queue_locked(Stream&& event) {
    pending_.append(event);event.reset();
    if(!owner())decoder_.foreign_calls_.fetch_add(1,std::memory_order_relaxed);
}
void Capture::drain() {
    {std::lock_guard guard(mutex_);if(!pending_.commands.empty())std::swap(draining_,pending_);}
    struct Reset {Stream& s;~Reset(){s.reset();}} reset{draining_};
    recorder_.sync_mapping();
    for(const auto& command:draining_.commands) {
        if(command.type==Op::lifetime) {
            const auto life=value<GuestMemory::PhysicalLifetime>(draining_.payload(command));
            need(recorder_.memory.physical_lifetime(life.address,life.size).generation==life.generation,"queued observer lifetime changed");
            recorder_.lifetime(life);
        }
        if(command.type==Op::bytes && command.value) {
            const auto life=recorder_.memory.physical_lifetime(command.address,command.length);
            need(life.generation==command.value>>2,"queued writer lifetime changed");
            recorder_.completed(life,command.address,command.length);
        }
    }
    recorder_.stream.append(draining_);
}
void Capture::flush() {
    if(owner()){Timer timer(*this);drain();decode();}
}
void Capture::decode() try {
#if CORE_CAPTURE_MODE >= 2
    StageTimer dispatch{decoder_.decode_dispatch_ms_,&decoder_.decode_ms,&decoder_.total_decode_ms};
#endif
    input_.begin();
    for(;consumed_<recorder_.stream.commands.size();++consumed_) {
        const auto& command=recorder_.stream.commands[consumed_];const auto bytes=recorder_.stream.payload(command);
        switch(command.type) {
        case Op::device:decoder_.apply_device(uint32_t(command.value),command.address,bytes);break;
        case Op::mapping:input_.mapping(command.value);break;
        case Op::lifetime:input_.lifetime(value<GuestMemory::PhysicalLifetime>(bytes));break;
        case Op::bytes:
            input_.bytes(command.address,bytes);
            if(command.value)input_.updates.push_back({command.address,bytes,command.value>>2,uint32_t(command.value&3)});
            break;
        case Op::inputs:{const auto v=value<Plan>(bytes);decoder_.requirements(requests_,v.device,v.indexed!=0,v.start,v.count,v.up!=0,v.drawing!=0,v.targets);break;}
        case Op::draw:{auto v=value<Draw>(bytes);site(v.site.pc,v.site.lr);decoder_.draw(v.device,v.primitive,v.start,v.count,v.base,v.indexed!=0,v.up,v.stride,v.up_draw!=0);break;}
        case Op::clear:{auto v=value<Clear>(bytes);site(v.site.pc,v.site.lr);decoder_.clear(v.device,v.count,v.rectangles,v.flags,v.color,v.depth,v.stencil);break;}
        case Op::resolve:{auto v=value<Resolve>(bytes);site(v.site.pc,v.site.lr);decoder_.resolve(v.device,v.args,v.depth,v.s92,v.s100);break;}
        case Op::end_frame:{const auto call=value<Site>(bytes);site(call.pc,call.lr);decoder_.end_frame(command.address);break;}
        case Op::callback:{auto v=value<Lock>(bytes);site(v.site.pc,v.site.lr);decoder_.callback(v.header,v.address,v.length);break;}
        case Op::lock:{auto v=value<Lock>(bytes);site(v.site.pc,v.site.lr);decoder_.lock(v.header,v.address,v.length);break;}
        case Op::readback:decoder_.check_readback(command.address,uint32_t(command.value));break;
        case Op::check:throw std::runtime_error("live mirror check in diagnostic capture stream");
        case Op::raw:{auto v=value<Raw>(bytes);auto input=bytes.subspan(sizeof(v));auto& cached=decoder_.raw_cache_[v.unit==64?0:1];
            if(!cached.bytes || cached.mask!=v.mask || cached.address!=v.address || !decoder_.registry_.matches(cached.bytes,0,input))cached.bytes=decoder_.registry_.blob(input);
            cached.mask=v.mask;cached.address=v.address;auto b=cached.bytes;
            decoder_.raw_writes_.push_back({v.pc,v.address,v.base,v.unit,v.mask,{Registry::id(b)}});decoder_.raw_write_bytes_.push_back(b);decoder_.constants_.reset();
#if CORE_CAPTURE_MODE >= 2
            ++decoder_.raw_constant_events_;
#endif
            break;}
        case Op::observer:{auto v=value<Event>(bytes);Call call{v.site.pc,v.site.lr,v.args};call.resource=v.resource;call.depth=v.depth;
            need(v.shader_size==bytes.size()-sizeof(v),"shader command extent");call.shader.resize(v.shader_size);std::memcpy(call.shader.data(),bytes.data()+sizeof(v),v.shader_size);
            site(call.pc,call.lr);decoder_.leave(call,v.result);break;}
        case Op::unlock:{auto v=value<Lock>(bytes);site(v.site.pc,v.site.lr);std::vector<Decoder::CompletedWrite> captured;
            for(const auto& update:input_.updates)captured.push_back({{update.address,uint32_t(update.bytes.size()),update.generation},{update.bytes.begin(),update.bytes.end()}});
            decoder_.unlock(v.header,captured);input_.updates.clear();break;}
        case Op::ring_finish:{auto v=value<Event>(bytes);Call call{v.site.pc,v.site.lr,v.args};call.resource=v.resource;call.depth=v.depth;decoder_.leave(call,v.result);input_.updates.clear();break;}
        }
    }
    need(input_.decoder_guest_reads==0,"decoder read guest memory");
} catch(...) {
    // Discard the rejected batch even when registry() is the caller, so a later entry cannot replay it.
    consumed_=recorder_.stream.commands.size();throw;
}
std::span<const std::byte> Capture::device(uint32_t address) {
    std::span<const std::byte> input;
    recorder_.sync_mapping();{std::lock_guard guard(mutex_);recorder_.frame=decoder_.frame_;recorder_.sequence=decoder_.sequence_+1;input=recorder_.device(address,Decoder::pc_,Decoder::lr_);}decode();return input;
}
void Capture::recycle() {
    need(consumed_==recorder_.stream.commands.size(),"recycle of unconsumed recorder batch");
    // shortcut: synchronous decode owns these inputs; async decode must lease its arena before recycling.
    input_.begin();recorder_.stream.commands.clear();recorder_.stream.data.clear();consumed_=0;
}
void Capture::physical(uint32_t address,uint32_t length) {
    std::lock_guard guard(mutex_);physical_locked(address,length);
}
void Capture::physical_locked(uint32_t address,uint32_t length) {
    GuestMemory::PhysicalLifetime life{};const bool mapped=recorder_.memory.try_physical_lifetime(address,length,life);
    // The same gate protects foreign Lock publication and the owner's complete input batch.
    if(mapped) {
        for(const auto& [header,ranges]:writers_)for(auto w:ranges)need(w.generation!=life.generation,"capture physical allocation has an active writer/alias");
        for(auto w:ring_ranges_)need(w.generation!=life.generation,"capture physical allocation has an active ring writer");
    }
    if(mapped)recorder_.physical(address,length,life);
}
void Capture::inputs(uint32_t device,std::span<const std::byte> device_bytes,bool indexed,uint32_t start,uint32_t count,bool up,bool drawing,uint32_t targets) {
    // shortcut: synchronous input planning needs a decoder reply; give Stage 2 recorder-owned reflection recipes.
    recorder_.stream.push_value(Op::inputs,Plan{device,uint32_t(indexed),start,count,uint32_t(up),uint32_t(drawing),targets});decode();
    {std::lock_guard guard(mutex_);
        for(auto r:requests_)if(r.physical)physical_locked(r.address,r.length);else recorder_.copy(r.address,r.length);
    }
    const auto declaration=span_word(device_bytes,11992);
    if(drawing && declaration){const auto n=word(declaration+24);need(n<=16,"capture declaration count");need(uint64_t(declaration)+52+uint64_t(n)*12<=GuestMemory::size,"capture declaration elements wrap");if(n)recorder_.copy(declaration+52,n*12);}
    if(indexed) {
        const auto header=span_word(device_bytes,12612),address=physical_address(word(header+24)),width=(word(header)&0x80000000u)?4u:2u;
        const auto span=(uint64_t(start)+count)*width;need(span<=UINT32_MAX && uint64_t(address)+span<=UINT32_MAX,"capture index span overflows");
        physical(address+start*width,uint32_t(span)-start*width);
    }
}
void Capture::draw(uint32_t device,uint32_t primitive,uint32_t start,uint32_t count,int32_t base,bool indexed,uint32_t up,uint32_t stride,bool up_draw) try {
    if(!decoder_.producer("draw"))return;Timer timer(*this);const Site call{Decoder::pc_,Decoder::lr_};drain();decode();
    if(decoder_.failed_)return;site(call.pc,call.lr);const auto device_bytes=this->device(device);inputs(device,device_bytes,indexed,start,count,up_draw || up!=0);
    if(up_draw || up){const auto size=uint64_t(count)*stride;need(size<=0x100000,"capture UP size exceeds original bound");recorder_.copy(up,uint32_t(size),Category::up);}
    recorder_.stream.push_value(Op::draw,Draw{call,device,primitive,start,count,base,uint32_t(indexed),up,stride,uint32_t(up_draw || up!=0)});decode();
} catch(...) {error();}
void Capture::clear(uint32_t device,uint32_t count,uint32_t rectangles,uint32_t flags,uint32_t color,uint64_t depth,uint32_t stencil) try {
    if(!decoder_.producer("clear"))return;Timer timer(*this);const Site call{Decoder::pc_,Decoder::lr_};drain();decode();if(decoder_.failed_)return;
    site(call.pc,call.lr);const auto device_bytes=this->device(device);inputs(device,device_bytes,false,0,0,false,false,(flags&15)|((flags&0x30)?16:0));need(!rectangles || count<=4096,"capture Clear rectangle range");if(rectangles && count)recorder_.copy(rectangles,count*16);
    recorder_.stream.push_value(Op::clear,Clear{call,device,count,rectangles,flags,color,stencil,depth});decode();
} catch(...) {error();}
void Capture::resolve(uint32_t device,std::array<uint32_t,8> args,uint64_t depth,uint32_t s92,uint32_t s100) try {
    if(!decoder_.producer("resolve"))return;Timer timer(*this);const Site call{Decoder::pc_,Decoder::lr_};drain();decode();if(decoder_.failed_)return;
    site(call.pc,call.lr);const auto device_bytes=this->device(device);need((args[1]&7)<5,"unknown Resolve source slot");inputs(device,device_bytes,false,0,0,false,false,1u<<(args[1]&7));need(args[3]!=0,"Resolve destination is null");const auto destination=recorder_.copy(args[3],52);
    uint32_t fetch[6];for(unsigned i=0;i<6;++i)fetch[i]=span_word(destination,28+4*i);
    // Resolve retains the raw recipe; only the destination's physical lifetime is required.
    physical(physical_address(fetch[1]&~0xFFFu),Decoder::texture_length(fetch));if(fetch[5]&~0xFFFu)physical(physical_address(fetch[5]&~0xFFFu),1);
    if(args[2])recorder_.copy(args[2],16);if(args[7])recorder_.copy(args[7]&~15u,16);if(s100)recorder_.copy(s100,64);
    recorder_.stream.push_value(Op::resolve,Resolve{call,device,args,depth,s92,s100});decode();
} catch(...) {error();}
void Capture::end_frame(uint32_t device) {
    if(!decoder_.producer("end_frame")){decoder_.foreign_frames_.fetch_add(1,std::memory_order_relaxed);return;}
    const Site call{Decoder::pc_,Decoder::lr_};
    auto report=[&] {
        {std::lock_guard guard(mutex_);decoder_.reader_exits=recorder_.reader_exits;decoder_.total_reader_exits=recorder_.total_reader_exits;recorder_.reader_exits=0;}
        decoder_.report_frame();++decoder_.frame_;
    };
    try {
        {Timer timer(*this);drain();decode();site(call.pc,call.lr);if(!decoder_.failed_){const auto device_bytes=this->device(device);inputs(device,device_bytes,false,0,0,false,false,1);}else {std::lock_guard guard(mutex_);recorder_.invalidate();}recorder_.stream.push(Op::end_frame,device,0,std::as_bytes(std::span(&call,1)));}
        decode();
#if CORE_CAPTURE_MODE >= 2
        const auto poll_begin=std::chrono::steady_clock::now();const auto queries=recorder_.memory.capture_watch_queries(),pages=recorder_.memory.capture_watch_pages();
#endif
        decoder_.dirty_pages_=recorder_.poll();
#if CORE_CAPTURE_MODE >= 2
        const auto poll_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-poll_begin).count();decoder_.record_ms+=poll_ms;decoder_.total_record_ms+=poll_ms;
        decoder_.frame_watch_queries=recorder_.memory.capture_watch_queries()-queries;decoder_.frame_watch_pages=recorder_.memory.capture_watch_pages()-pages;
#endif
#if CORE_CAPTURE_MODE >= 2
        const auto observers=observer_record_ms_.exchange(0);decoder_.record_ms+=observers;decoder_.total_record_ms+=observers;
#endif
        if(decoder_.frame_failures_){std::lock_guard guard(mutex_);recorder_.invalidate();ring_ranges_.clear();writers_.clear();}
        report();
    }catch(...) {
        error(); // Diagnostic rethrows; nonstrict modes must still advance the failed logical frame.
        decoder_.end_frame(device);report();
    }
    recorder_.reset_frame();consumed_=0;
}
void Capture::constants(uint32_t) {if(!owner())decoder_.foreign_calls_.fetch_add(1,std::memory_order_relaxed);}
void Capture::callback(uint32_t type,uint32_t routine,uint32_t argument) try {
    ObserverTimer timer(*this);
    auto& s=event_stream();s.push_value(Op::callback,Lock{{Decoder::pc_,Decoder::lr_},type,routine,argument});queue(std::move(s));
} catch(...) {error();}
void Capture::lock(uint32_t header,uint32_t address,uint32_t length) try {
    ObserverTimer timer(*this);
    const auto life=recorder_.memory.physical_lifetime(address,length);auto& s=event_stream();s.push_value(Op::lifetime,life);s.push_value(Op::lock,Lock{{Decoder::pc_,Decoder::lr_},header,address,length});
    {std::lock_guard guard(mutex_);
        for(const auto& [other,writes]:writers_)if(other!=header)for(auto w:writes)need(w.generation!=life.generation,"capture physical allocation has an active writer/alias");
        auto& ranges=writers_[header];
        for(const auto& w:ranges)if(w.address==address && w.length==length && w.generation==life.generation)return;
        ranges.push_back({address,length,life.generation});queue_locked(std::move(s));}
    flush();
} catch(...) {error();}
Call Capture::enter(uint32_t pc,uint32_t lr,std::array<uint64_t,8> args) try {
    ObserverTimer timer(*this);site(pc,lr);
    if((pc==0x827FBF08 || pc==0x827FBF38 || pc==0x827FBFB8) && !decoder_.producer("ring observer"))return {};
    Call call{pc,lr,args};
    if(mask_reader(pc)) {
        uint32_t d=uint32_t(args[0]);if(pc==0x827918B0)d=word(d+4);if(pc==0x827AAA98 || pc==0x827AD510)d=word(d);
        std::lock_guard guard(mutex_);recorder_.reader_enter(d,pc);call.mask_device=d;return call;
    }
    if(pc==0x824ED770 || pc==0x824ED588) {
        // PPC registers may sign-extend a 32-bit guest pointer.
        const auto address=uint32_t(args[0]);need(address<=UINT32_MAX-8,"capture shader address wraps");const auto n=uint64_t(word(address+4))+word(address+8);
        need(n>=36 && n<=0x100000,"capture shader extent");need(recorder_.memory.is_committed(uint32_t(args[0]),n),"unmapped shader bytes");call.shader.resize(size_t(n));recorder_.memory.read(uint32_t(args[0]),call.shader.data(),n);
    }
    if(pc==0x824F0B68 || pc==0x827FBFB8) {
        call.resource=pc==0x824F0B68?uint32_t(args[0]):ring_;call.depth=call.resource?word(call.resource)&0xF00:0;
        if(call.depth==0x100) {
            std::lock_guard guard(mutex_);if(pc==0x824F0B68 && !writers_.contains(call.resource))for(unsigned i=0;i<2;++i)if(args[i+1]) {
                need(call.resource<=UINT32_MAX-24,"Unlock header wraps");const auto packed=word(call.resource+20+4*i);if(packed==0xFFFF0000)continue;
                auto units=[](uint32_t n){return n&0x8000?(n&0x7FFF)*16:n;};const auto first=units(packed>>16),last=units(packed&65535);
                need(last>=first,"Unlock dirty interval reversed");const auto backing=physical_address(uint32_t(args[i+1]))&~127u;const uint64_t a=uint64_t(backing)+uint64_t(first)*128,n=uint64_t(last-first)*128;
                need(a<=UINT32_MAX && n<=UINT32_MAX,"Unlock dirty interval wraps");if(n) {auto life=recorder_.memory.physical_lifetime(uint32_t(a),uint32_t(n));writers_[call.resource].push_back({uint32_t(a),uint32_t(n),life.generation});call.implicit_writer=true;}
            }
        }
    }
    if(pc==0x82508890 || pc==0x825084F8) {
        const uint32_t unit=pc==0x82508890?64:4;const auto mask=args[1];if(mask) {
            Raw raw{pc,uint32_t(args[3]),uint32_t(args[2]),unit,mask};std::array<std::byte,sizeof(Raw)+4096> bytes;std::memcpy(bytes.data(),&raw,sizeof(raw));size_t at=sizeof(raw);
            for(unsigned i=0;i<64;++i)if(mask&(UINT64_C(1)<<(63-i))){const uint64_t a=uint64_t(raw.address)+uint64_t(i)*unit;need(a<=UINT32_MAX && recorder_.memory.is_committed(uint32_t(a),unit),"raw constant source wraps or unmapped");recorder_.memory.read(uint32_t(a),bytes.data()+at,unit);at+=unit;}
            auto& s=event_stream();s.push(Op::raw,0,0,std::span(bytes).first(at),Category::constants);queue(std::move(s));
        }
        return {};
    }
    if(pc==0x824F1C08 && args[6] && args[7]) {auto& s=event_stream();const auto life=recorder_.memory.physical_lifetime(uint32_t(args[6]),uint32_t(args[7]));s.push_value(Op::lifetime,life);s.push(Op::readback,uint32_t(args[6]),args[7]);queue(std::move(s));}
    return call;
} catch(...) {error();return {};}
void Capture::leave(const Call& call,uint32_t result) try {
    ObserverTimer timer(*this);
    if(call.mask_device){std::lock_guard guard(mutex_);recorder_.reader_leave(call.mask_device);}
    if(!call.pc)return;
    switch(call.pc) {
    case 0x824ED770:case 0x824ED588:case 0x824F0F18:case 0x824F0FF0:case 0x824F1F50:
    case 0x824F1C08:case 0x824F0B68:case 0x827FBF08:case 0x827FBF38:case 0x827FBFB8:break;
    default:
#if CORE_CAPTURE_MODE >= 2
        if(owner())switch(call.pc) {
        case 0x824EB758:case 0x824EB830:case 0x824EB908:case 0x824EB968:case 0x824EB9C8:case 0x824EBA20:
        case 0x824EBD08:case 0x824EBB00:case 0x82500B38:case 0x82503C78:case 0x82504318:++decoder_.constant_events_;break;
        }
#endif
        if(!owner())decoder_.foreign_calls_.fetch_add(1,std::memory_order_relaxed);return;
    }
    site(call.pc,call.lr);const auto pc=call.pc;const auto& a=call.args;auto& s=event_stream();
    auto copy=[&](uint32_t address,uint32_t n){need(recorder_.memory.is_committed(address,n),"unmapped observer bytes");s.push(Op::bytes,address,0,std::as_bytes(std::span(recorder_.memory.base()+address,n)),Category::inputs);};
    if(pc==0x824F1C08){if(result)lock(uint32_t(a[0]),result,uint32_t(a[7]));return;}
    if(pc==0x824F0B68 && call.depth==0x100) {
        need((word(call.resource)&0xF00)==0,"original outer Unlock did not complete");
        {std::lock_guard guard(mutex_);const auto it=writers_.find(call.resource);
            if(it!=writers_.end())for(auto w:it->second) {
                s.push_value(Op::lifetime,recorder_.memory.physical_lifetime(w.address,w.length));
                if(call.implicit_writer)s.push_value(Op::lock,Lock{{pc,call.lr},call.resource,w.address,w.length});
                recorder_.writer(w.address,w.length,w.generation,s);
            }
            s.push_value(Op::unlock,Lock{{pc,call.lr},call.resource,0,0});queue_locked(std::move(s));
            if(it!=writers_.end())writers_.erase(it);
        }
        flush();return;
    }

    if(pc==0x824F0B68)return;
    if(pc==0x827FBF08) {
        need(ring_ranges_.empty(),"dynamic ring re-registered while a writer is active");ring_=uint32_t(a[0]);need(ring_ && a[1],"null/empty dynamic ring registration");ring_address_=word(ring_+24)&~3u;ring_length_=uint32_t(a[1]);ring_generation_=recorder_.memory.physical_lifetime(ring_address_,ring_length_).generation;
        copy(ring_+24,4);s.push_value(Op::lifetime,recorder_.memory.physical_lifetime(ring_address_,ring_length_));
    }
    if(pc==0x827FBF38) {
        const auto address=word(uint32_t(a[0])),n=uint32_t(a[1]);const auto life=recorder_.memory.physical_lifetime(address,n);
        need(ring_ && n && life.generation==ring_generation_ && address>=ring_address_ && uint64_t(address)+n<=uint64_t(ring_address_)+ring_length_,"invalid dynamic ring allocation lifetime/range");
        for(auto w:ring_ranges_)need(uint64_t(address)+n<=w.address || uint64_t(w.address)+w.length<=address,"overlapping active dynamic ring ranges");
        ring_ranges_.push_back({address,n,life.generation});copy(uint32_t(a[0]),4);s.push_value(Op::lifetime,life);
    }
    if(pc==0x827FBFB8) {
        if(call.depth!=0x100)return;need(ring_ && (word(ring_)&0xF00)==0,"original outer ring finish did not complete");copy(ring_,4);
        for(auto w:ring_ranges_){s.push_value(Op::lifetime,recorder_.memory.physical_lifetime(w.address,w.length));recorder_.writer(w.address,w.length,w.generation,s);}ring_ranges_.clear();
    }
    Event event{{pc,call.lr},a,result,call.resource,call.depth,uint32_t(call.shader.size())};
    if(call.shader.empty())s.push_value(pc==0x827FBFB8?Op::ring_finish:Op::observer,event);
    else {
        std::vector<std::byte> bytes(sizeof(event)+call.shader.size());std::memcpy(bytes.data(),&event,sizeof(event));std::memcpy(bytes.data()+sizeof(event),call.shader.data(),call.shader.size());
        s.push(Op::observer,0,0,bytes);
    }
    queue(std::move(s));
} catch(...) {error();}
}
