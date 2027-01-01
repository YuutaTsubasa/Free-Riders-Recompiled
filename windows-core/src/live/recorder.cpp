// SPDX-License-Identifier: GPL-3.0-or-later
#include "recorder.h"
#include "../shaders/container.h"
#include "race_state.h"
#include "photo_mode.h"
#include "photo_target.h"
#include "state.h"
#include "../diagnostics.h"
#include <bit>
#include <cstring>
#include <utility>
#include <xxhash.h>

namespace core::live {
using namespace capture;
using namespace capture::payload;
namespace {
thread_local Site current_site{};
void need(bool ok,const char* why) {if(!ok)throw std::runtime_error(why);}
template<class T> T value(std::span<const std::byte> bytes) {need(bytes.size()>=sizeof(T),"short live recorder payload");T out;std::memcpy(&out,bytes.data(),sizeof(out));return out;}
uint32_t physical_address(uint32_t v) {
    if(v>=0xE0000000u)return v;
    const uint64_t a=0xDFFFF000ull+(v&0x1FFFFFFFu);need(a<=UINT32_MAX,"live physical address overflow");return uint32_t(a);
}
Stream& event_stream() {thread_local Stream s;s.reset();
#if CORE_CAPTURE_MODE >= 2
    s.profile=false;
#endif
    return s;
}
}
struct Recorder::Timer {
    Recorder& r;bool outer;std::chrono::steady_clock::time_point start;uint64_t tsc=0;
    inline static thread_local unsigned depth=0;
    explicit Timer(Recorder& r):r(r),outer(depth++==0 && r.owner()) {
        if(r.l4c_.flags&l4c_timer){if(outer)tsc=__rdtsc();}else start=std::chrono::steady_clock::now();
    }
    ~Timer() {if(outer){if(r.l4c_.flags&l4c_timer)r.clock_.record_ticks+=__rdtsc()-tsc;
        else r.record_ms_+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();}--depth;}
};
Recorder::Recorder(GuestMemory& memory,GraphicsBackend& backend):recorder_(memory,true),backend_(backend) {
    backend.texture_reader([&memory](uint32_t physical,uint32_t length) {
        need(physical>=4096 && uint64_t(physical)+length<=512u<<20,"live texture physical range");
        const auto address=uint32_t(0xDFFFF000ull+physical);
        try {const auto life=memory.physical_lifetime(address,length);return memory.snapshot_physical(address,length,life.generation);}
        catch(const std::exception& e){throw TextureReadUnavailable(e.what());}
    });
    backend.texture_writer([&memory](uint32_t physical,uint64_t generation,std::span<const std::byte> bytes) {
        need(physical>=4096 && uint64_t(physical)+bytes.size()<=512u<<20,"live readback physical range");
        const auto address=uint32_t(0xDFFFF000ull+physical);
        memory.write_physical(address,generation,bytes);
    });
#if CORE_CAPTURE_MODE >= 2
    pending_.profile=draining_.profile=false;
#endif
}
void Recorder::producer(const char* why) {
    auto owner=owner_.load(std::memory_order_acquire);const auto current=GetCurrentThreadId();
    if(!owner && owner_.compare_exchange_strong(owner,current,std::memory_order_acq_rel)){recorder_.clock=&clock_;return;}
    need(owner==current,why);recorder_.clock=&clock_;
}
void Recorder::site(uint32_t pc,uint32_t lr) {current_site={pc,lr};}
uint32_t Recorder::word(uint32_t a) {need(recorder_.memory.is_committed(a,4),"unmapped live recorder word");uint32_t n;recorder_.memory.read(a,&n,4);return __builtin_bswap32(n);}
void Recorder::queue_locked(Stream&& s) {pending_.append(s);s.reset();}
void Recorder::queue(Stream&& s) {{std::lock_guard lock(mutex_);queue_locked(std::move(s));}if(l4c_.flags&l4c_batch){if(owner()){drain();batch();}}else flush();}
void Recorder::drain() {
    if(!owner())return;
    RecScope phase(&clock_,RecPhase::drain);
    std::lock_guard guard(mutex_);
    auto& events=draining_;
    if(!pending_.commands.empty())std::swap(events,pending_);
    recorder_.sync_mapping();
    for(auto c:events.commands) {
        auto bytes=events.payload(c);
        if((l4c_.flags&l4c_counters) && c.type==capture::Op::bytes && !c.value)recorder_.recording.rec_bytes_inputs+=c.length;
        if(c.type==capture::Op::lifetime) {
            auto life=value<GuestMemory::PhysicalLifetime>(bytes);
            need(recorder_.memory.physical_lifetime(life.address,life.size).generation==life.generation,"stale live observer lifetime");recorder_.lifetime(life);
        }
        if(c.type==capture::Op::bytes && c.value) {
            auto life=recorder_.memory.physical_lifetime(c.address,c.length);
            need(life.generation==c.value>>2,"stale live writer generation");recorder_.completed(life,c.address,c.length);
            recorder_.sent(c.address,bytes);
        }
        if(c.type==capture::Op::observer) {
            auto event=value<Event>(bytes);
            if((event.site.pc==0x824ED770 || event.site.pc==0x824ED588) && event.result) {
                auto raw=bytes.subspan(sizeof(Event));need(raw.size()==event.shader_size,"live shader extent");
                auto code=std::span(reinterpret_cast<const uint8_t*>(raw.data()),raw.size());
                auto& slots=programs_[event.result].fetches;slots.clear();
                try {slots=sfr::shaders::reflect_vertex_fetches(code,bool(l4e_flags()&l4e_narrow2));}
                catch(const std::exception& e){diagnostic_log("LIVE reflection object=0x%08X error=%s\n",event.result,e.what());}
            }
            if(event.site.pc==0x824F1F50 && !event.result)programs_.erase(uint32_t(event.args[0]));
        }
    }
    recorder_.stream.append(events);events.reset();
}
void Recorder::flush() {
    if(!owner())return;
    drain();
    handover();
}
void Recorder::handover() {
    if(!owner())return;
    RecScope phase(&clock_,RecPhase::handover);
    if(!recorder_.stream.commands.empty()) {
        if(photo_)backend_.photo_paused(race_running([&](uint64_t address,unsigned width){return guest_read(address,width);},true));
        recorder_.recording.rec_stream_grows+=recorder_.stream.grows;recorder_.recording.rec_stream_presized+=recorder_.stream.presized;
        if(l4c_.flags&l4c_counters){++recorder_.recording.rec_flushes;recorder_.recording.rec_commands+=recorder_.stream.commands.size();}
        if(l4c_.flags&l4c_stream_pool)backend_.record(recorder_.stream);else backend_.record(recorder_.stream.commands,recorder_.stream.data);
    }
    recorder_.stream.reset();
#if CORE_CAPTURE_MODE >= 2
    recorder_.stream.profile=false;
#endif
    batch_draws_=0;
}
void Recorder::batch() {
    if(batch_draws_>=l4c_.batch_draws || recorder_.stream.data.size()+recorder_.stream.commands.size()*sizeof(capture::Command)>=l4c_.batch_bytes)handover();
}
void Recorder::pso_boundary() {
    // Keep this flush/phase marker even when the animated guest loading gate owns the wait.
    if(!pso1_ || !recorder_.memory.is_committed(0x83E52F8C,4))return;
    if(backend_.pso_racing(word(0x83E52F8C)!=0)){flush();backend_.pso_gate();}
}
// F4b: once per Present, read the scene manager's pending race request (see pso_calib_phase). Pure observation:
// every read is checked for commitment and nothing is written to guest memory.
void Recorder::pso_calib_boundary() {
    if(!pso1_ || !calib_ || !recorder_.memory.is_committed(pso_calib_manager,4))return;
    const uint32_t manager=word(pso_calib_manager);
    std::optional<uint32_t> phase;
    if(manager && !(manager&3) && uint64_t(manager)+pso_calib_variant<UINT32_MAX &&
        recorder_.memory.is_committed(manager+pso_calib_request,pso_calib_variant+1-pso_calib_request)) {
        uint8_t course=0,variant=0;
        recorder_.memory.read(manager+pso_calib_course,&course,1);recorder_.memory.read(manager+pso_calib_variant,&variant,1);
        phase=pso_calib_phase(word(manager+pso_calib_request),course,variant);
    }
    if(const auto id=calib_watch_.observe(phase))backend_.pso_calib(*id);
}
// B7: once per Present, notice a Grand Prix race ending and name the next course for the warm queue (pure observation).
void Recorder::pso_gpnext_boundary() {
    if(!pso1_ || !gpnext_)return;
    if(const auto id=gpnext_watch_.observe(pso_gp_race([&](uint64_t address,unsigned width){return guest_read(address,width);})))backend_.pso_gpnext(*id);
}
std::optional<uint32_t> Recorder::guest_read(uint64_t address,unsigned width) {
    if(address+width>UINT32_MAX || !recorder_.memory.is_committed(uint32_t(address),width))return {};
    uint32_t n=0;recorder_.memory.read(uint32_t(address),&n,width);
    return width==4?__builtin_bswap32(n):n;
}
void Recorder::check(uint32_t address,uint32_t length,uint32_t kind,uint32_t slot) {
    if(!l4c_.check || !length)return;
    need(recorder_.memory.is_committed(address,length),"L4C unmapped check range");
    recorder_.stream.push_value(capture::Op::check,Check{address,length,kind,slot,current_site.pc,current_site.lr,XXH3_64bits(recorder_.memory.base()+address,length)});
}
void Recorder::physical(uint32_t address,uint32_t length) {
    if(!length)return;
    recorder_.physical(address,length,input_lifetime(address,length));
}
GuestMemory::PhysicalLifetime Recorder::input_lifetime(uint32_t address,uint32_t length) {
    const auto life=recorder_.memory.physical_lifetime(address,length);
    for(const auto& [h,ranges]:writers_)for(auto w:ranges)need(w.generation!=life.generation,"live input has active writer/alias");
    for(auto w:ring_ranges_)need(w.generation!=life.generation,"live input has active ring writer");
    return life;
}
void Recorder::draw(uint32_t device,uint32_t primitive,uint32_t start,uint32_t count,int32_t base,bool indexed,uint32_t up,uint32_t stride,bool up_draw) {
    producer("live draw on foreign thread");if(skip_){layout_=0;return;}
    pso_boundary();recorder_.clock=&clock_;Timer timer(*this);
    if(l4c_.flags&l4c_batch)drain();else flush();
    RecScope phase(&clock_,RecPhase::plan);
    {std::lock_guard lock(mutex_);
        recorder_.device(device,current_site.pc,current_site.lr);
        targets(device);
        auto copy=[&](uint32_t a,uint32_t n){if(n)recorder_.copy(a,n);};
        const auto declaration=word(device+11992);
        std::span<const std::byte> elements;
        if(declaration){const auto n=word(declaration+24);need(n<=16,"live declaration count");copy(declaration,28);copy(declaration+52,n*12);
            elements=std::as_bytes(std::span(recorder_.memory.base()+declaration+52,n*12));}
        recorder_.pc=current_site.pc;recorder_.lr=current_site.lr;
        uint64_t lo=start,hi=uint64_t(start)+count-(count!=0);bool bounds=count!=0,bounds_read=!indexed;
        const auto read_bounds=[&] {
            bounds_read=true;
            const auto header=word(device+12612),width=(word(header)&0x80000000u)?4u:2u;
            need((uint64_t(start)+count)*width<=word(header+28),"live index range exceeds header");
            const auto a=uint64_t(physical_address(word(header+24)))+uint64_t(start)*width;
            need(a<=UINT32_MAX && uint64_t(count)*width<=UINT32_MAX,"live index address wraps");const auto address=uint32_t(a);
            const auto life=input_lifetime(address,count*width);
            recorder_.memory.snapshot_physical(address,count*width,life.generation,index_scratch_);
            const auto range=index_bounds(index_scratch_,width,base);lo=range.lo;hi=range.hi;bounds=range.valid;
        };
        const auto program=programs_.find(word(device+12872));bool eligible_draw=false;
        std::array<bool,96> visited{};
        if(program!=programs_.end())for(const auto& fetch:program->second.fetches) {
            const auto slot=fetch.slot;need(slot<visited.size(),"live vertex fetch slot");if(visited[slot])continue;visited[slot]=true;
            if(up_draw && slot==95)continue;
            const auto n=word(device+1156+8*slot)&0x03FFFFFCu;
            const auto address=physical_address(word(device+1152+8*slot)&0x1FFFFFFCu);
            uint32_t first=0,length=n;bool eligible=false;
            if(((l4c_.flags&l4c_narrow) || (l4e_flags()&l4e_narrow2)) && !up_draw && !up && bounds && n) {
                const auto life=recorder_.memory.physical_lifetime(address,n);
                if(recorder_.needs_copy(address,n,life)) {
                    const auto resolved=[&](auto f){return (l4e_flags()&l4e_narrow2)?resolved_vertex_fetch(f,elements,recorder_.devices.at(device).shadow):f;};
                    const bool plain=std::all_of(program->second.fetches.begin(),program->second.fetches.end(),[&](auto f){if(f.slot!=slot)return true;f=resolved(f);return f.plain_index && f.stride_words && f.offset_words>=0 && sfr::shaders::format_bytes(f.format);});
                    if(plain && !bounds_read)read_bounds();
                    uint32_t begin=n,end=0;eligible=true;
                    for(auto f:program->second.fetches)if(f.slot==slot) {
                        f=resolved(f);
                        const auto r=narrow_fetch(n,f.stride_words*4,f.offset_words,sfr::shaders::format_bytes(f.format),lo,hi,bool((l4e_flags()&l4e_narrow2) && f.rounded_index));
                        if(!bounds || !f.plain_index || !f.format || !r.eligible || !vertex_index_bound(f,recorder_.devices.at(device).shadow,hi)){eligible=false;break;}
                        if(r.length){begin=std::min(begin,r.first);end=std::max(end,r.first+r.length);}
                    }
                    if(!end)eligible=false;
                    if(eligible){first=begin;length=end-begin;eligible_draw=true;
                        if(l4c_.flags&l4c_counters)recorder_.recording.rec_narrow_bytes_saved+=recorder_.pending_bytes(address,n,life)-recorder_.pending_bytes(address+first,length,life);
                        if(l4c_.check && first){const Check withheld{address,first,0,slot,current_site.pc,current_site.lr,0};recorder_.stream.push(capture::Op::check,0,2,std::as_bytes(std::span(&withheld,1)));}
                    }
                }
            }
            recorder_.kind=0;recorder_.slot=slot;physical(address+first,length);check(address+first,length,0,slot);
            if(eligible && l4c_.check && first+length<n){const Check withheld{address+first+length,n-first-length,0,slot,current_site.pc,current_site.lr,0};recorder_.stream.push(capture::Op::check,0,2,std::as_bytes(std::span(&withheld,1)));}
        }
        if(indexed) {
            const auto header=word(device+12612);copy(header,32);
            const auto width=(word(header)&0x80000000u)?4u:2u;
            need((uint64_t(start)+count)*width<=word(header+28),"live index range exceeds header");
            recorder_.kind=1;recorder_.slot=0;const auto address=physical_address(word(header+24))+start*width;
            physical(address,count*width);check(address,count*width,1,0);
        }
        if(eligible_draw && (l4c_.flags&l4c_counters))++recorder_.recording.rec_narrow_eligible_draws;
        if(up_draw || up){need(uint64_t(count)*stride<=UINT32_MAX,"live UP bytes wrap");if(count*stride)recorder_.copy(up,count*stride,Category::up);}
        RecScope push(&clock_,RecPhase::push);
        const Draw payload{current_site,device,primitive,start,count,base,uint32_t(indexed),up,stride,uint32_t(up_draw || up!=0)};
        recorder_.stream.push(capture::Op::draw,0,std::exchange(layout_,0),std::as_bytes(std::span(&payload,1)));
    }
    if(l4c_.flags&l4c_batch){drain();++batch_draws_;batch();}else flush();
}
void Recorder::end_frame() {
    producer("live Present on foreign thread");
    pso_boundary();pso_calib_boundary();pso_gpnext_boundary();
    if(photo::mode.active.load(std::memory_order_relaxed) && photo::mode.target_needed.load(std::memory_order_relaxed))
        if(const auto target=photo::rider_target([&](uint64_t a,unsigned n){return guest_read(a,n);}))photo::mode.target(*target);
    if(photo_)backend_.photo_paused(race_running([&](uint64_t address,unsigned width){return guest_read(address,width);},true));
    if(recorder_.memory.is_committed(0x83E52F8C,4)) { // S5B-P3 interpolation gate; adaptive interpolation samples the race proper
        const bool racing=word(0x83E52F8C)!=0;
        const auto read=[&](uint64_t address,unsigned width){return guest_read(address,width);};
        backend_.frame_racing(racing,racing && race_running(read),racing && (race_running(read,true) || race_menu(read)));
    }
    recorder_.clock=&clock_;
    {Timer timer(*this);flush();RecScope phase(&clock_,RecPhase::poll);
        {std::unique_lock guard(mutex_,std::defer_lock);if(l4e_flags()&l4e_writer_clean)guard.lock();
            const auto pages=recorder_.poll();if(l4c_.flags&l4c_counters)recorder_.recording.rec_dirty_pages+=pages;
            if(l4c_.check)recorder_.stream.push(capture::Op::check,0,1,std::as_bytes(recorder_.memory.capture_dirty_pages()));}
        if(l4c_.check)handover();}
    Recording stats;
    {std::lock_guard guard(mutex_);stats=std::exchange(recorder_.recording,{});}
    stats.record_ms=std::exchange(record_ms_,0.0);clock_.finish(stats,bool(l4c_.flags&l4c_timer));
    backend_.record_stats(stats);{std::lock_guard guard(mutex_);++recorder_.frame;}
    capture::Stream::end_frame();
}
void Recorder::resolve(std::array<uint32_t,8> args,uint64_t depth,uint32_t s92,uint32_t s100) {
    producer("live Resolve on foreign thread");if(skip_)return;
    pso_boundary();Timer timer(*this);flush();
    {std::lock_guard guard(mutex_);
        recorder_.device(args[0],current_site.pc,current_site.lr);targets(args[0]);
        need(args[3] && recorder_.memory.is_committed(args[3],52),"unmapped live Resolve destination");
        recorder_.copy(args[3],52);
        if(args[3]!=0x71702000) {
            const auto address=physical_address(word(args[3]+32)&~4095u);
            const auto life=recorder_.memory.physical_lifetime(address,1);
            if(l4c_.flags&l4c_batch)handover();backend_.gpu_written(life.address,life.size);
            recorder_.lifetime(life);recorder_.stream.push_value(capture::Op::lifetime,life);
        }
        if(args[2])recorder_.copy(args[2],16);
        if(args[4])recorder_.copy(args[4],8);
        if(args[7])recorder_.copy(args[7]&~15u,16);
        if(s100)recorder_.copy(s100,64);
        recorder_.stream.push_value(capture::Op::resolve,Resolve{current_site,args[0],args,depth,s92,s100});}
    flush();
}
void Recorder::targets(uint32_t device) {
    // These clear controls have direct stores outside the render-word dirty windows.
    for(auto [at,n]:{std::pair{0x2ABCu,1u},std::pair{0x2F00u,4u}}) {
        auto bytes=std::as_bytes(std::span(recorder_.memory.base()+device+at,n));auto& shadow=recorder_.devices.at(device).shadow;
        if(std::memcmp(shadow.data()+at,bytes.data(),n)){std::memcpy(shadow.data()+at,bytes.data(),n);recorder_.stream.push(capture::Op::device,at,device,bytes);if(l4c_.flags&l4c_counters)recorder_.recording.rec_bytes_device+=n;}
    }
    for(unsigned i=0;i<5;++i) {
        const auto handle=word(device+12616+i*4);
        if(handle && handle!=0x71700000 && handle!=0x71701000)recorder_.copy(handle,48);
    }
}
void Recorder::clear(uint32_t device,uint32_t count,uint32_t rectangles,uint32_t flags,uint32_t color,uint64_t depth,uint32_t stencil) {
    producer("live clear on foreign thread");if(skip_){layout_=0;return;}
    pso_boundary();Timer timer(*this);flush();
    {std::lock_guard guard(mutex_);recorder_.device(device,current_site.pc,current_site.lr);targets(device);
        need(count<=4096,"live clear rectangle count");if(rectangles && count)recorder_.copy(rectangles,count*16);
        const capture::payload::Clear payload{current_site,device,count,rectangles,flags,color,stencil,depth};
        recorder_.stream.push(capture::Op::clear,0,std::exchange(layout_,0),std::as_bytes(std::span(&payload,1)));}
    flush();
}
void Recorder::lock(uint32_t header,uint32_t address,uint32_t length) {
    Timer timer(*this);
    if(l4c_.flags&l4c_batch)flush();
    const auto life=recorder_.memory.physical_lifetime(address,length);
    bool already_locked=false;
    {std::lock_guard guard(mutex_);
        for(const auto& [other,writes]:writers_)for(auto w:writes) {
            need(other==header || w.generation!=life.generation,"capture physical allocation has an active writer/alias");
            if(other==header && w.address==address && w.length==length && w.generation==life.generation)return;
            already_locked|=w.generation==life.generation;
        }}
    flush();if(!already_locked)backend_.readback(address,length);
    auto& s=event_stream();s.push_value(capture::Op::lifetime,life);s.push_value(capture::Op::lock,Lock{{current_site.pc,current_site.lr},header,address,length});
    {std::lock_guard guard(mutex_);
        for(const auto& [other,writes]:writers_)if(other!=header)for(auto w:writes)need(w.generation!=life.generation,"capture physical allocation has an active writer/alias");
        auto& ranges=writers_[header];
        for(const auto& w:ranges)if(w.address==address && w.length==length && w.generation==life.generation)return;
        ranges.push_back({address,length,life.generation});queue_locked(std::move(s));}
    flush();
}
Call Recorder::enter(uint32_t pc,uint32_t lr,std::array<uint64_t,8> args) {
    site(pc,lr);
    if(pc==0x827FBF08 || pc==0x827FBF38 || pc==0x827FBFB8)producer("live ring observer on foreign thread");
    Timer timer(*this);RecScope phase(owner()?&clock_:nullptr,RecPhase::observer);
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
            auto& s=event_stream();s.push(capture::Op::raw,0,0,std::span(bytes).first(at),Category::constants);queue(std::move(s));
        }
        return {};
    }
    if(pc==0x824F1C08 && args[6] && args[7]) {
        bool locked;{std::lock_guard guard(mutex_);locked=writers_.contains(uint32_t(args[0]));}
        if(!locked){flush();backend_.readback(uint32_t(args[6]),uint32_t(args[7]));}
        auto& s=event_stream();const auto life=recorder_.memory.physical_lifetime(uint32_t(args[6]),uint32_t(args[7]));
        s.push_value(capture::Op::lifetime,life);s.push(capture::Op::readback,uint32_t(args[6]),args[7]);queue(std::move(s));
    }
    return call;
}
void Recorder::leave(const Call& call,uint32_t result) {
    Timer timer(*this);RecScope phase(owner()?&clock_:nullptr,RecPhase::observer);
    if(call.mask_device){std::lock_guard guard(mutex_);recorder_.reader_leave(call.mask_device);}
    if(!call.pc)return;
    switch(call.pc) {
    case 0x824ED770:case 0x824ED588:case 0x824F0F18:case 0x824F0FF0:case 0x824F1F50:
    case 0x824F1C08:case 0x824F0B68:case 0x827FBF08:case 0x827FBF38:case 0x827FBFB8:break;
    default:return;
    }
    site(call.pc,call.lr);const auto pc=call.pc;const auto& a=call.args;auto& s=event_stream();
    auto copy=[&](uint32_t address,uint32_t n){need(recorder_.memory.is_committed(address,n),"unmapped observer bytes");s.push(capture::Op::bytes,address,0,std::as_bytes(std::span(recorder_.memory.base()+address,n)),Category::inputs);};
    if(pc==0x824F1C08){if(result)lock(uint32_t(a[0]),result,uint32_t(a[7]));return;}
    if(pc==0x824F0B68 && call.depth==0x100) {
        need((word(call.resource)&0xF00)==0,"original outer Unlock did not complete");
        {std::lock_guard guard(mutex_);const auto it=writers_.find(call.resource);
            if(it!=writers_.end())for(auto w:it->second) {
                s.push_value(capture::Op::lifetime,recorder_.memory.physical_lifetime(w.address,w.length));
                if(call.implicit_writer)s.push_value(capture::Op::lock,Lock{{pc,call.lr},call.resource,w.address,w.length});
                recorder_.pc=pc;recorder_.lr=call.lr;recorder_.writer(w.address,w.length,w.generation,s);
            }
            s.push_value(capture::Op::unlock,Lock{{pc,call.lr},call.resource,0,0});queue_locked(std::move(s));
            if(it!=writers_.end())writers_.erase(it);
        }
        flush();return;
    }

    if(pc==0x824F0B68)return;
    if(pc==0x827FBF08) {
        need(ring_ranges_.empty(),"dynamic ring re-registered while a writer is active");ring_=uint32_t(a[0]);need(ring_ && a[1],"null/empty dynamic ring registration");ring_address_=word(ring_+24)&~3u;ring_length_=uint32_t(a[1]);ring_generation_=recorder_.memory.physical_lifetime(ring_address_,ring_length_).generation;
        copy(ring_+24,4);s.push_value(capture::Op::lifetime,recorder_.memory.physical_lifetime(ring_address_,ring_length_));
    }
    if(pc==0x827FBF38) {
        const auto address=word(uint32_t(a[0])),n=uint32_t(a[1]);const auto life=recorder_.memory.physical_lifetime(address,n);
        need(ring_ && n && life.generation==ring_generation_ && address>=ring_address_ && uint64_t(address)+n<=uint64_t(ring_address_)+ring_length_,"invalid dynamic ring allocation lifetime/range");
        for(auto w:ring_ranges_)need(uint64_t(address)+n<=w.address || uint64_t(w.address)+w.length<=address,"overlapping active dynamic ring ranges");
        ring_ranges_.push_back({address,n,life.generation});copy(uint32_t(a[0]),4);s.push_value(capture::Op::lifetime,life);
    }
    if(pc==0x827FBFB8) {
        if(call.depth!=0x100)return;need(ring_ && (word(ring_)&0xF00)==0,"original outer ring finish did not complete");copy(ring_,4);
        std::lock_guard guard(mutex_);recorder_.pc=pc;recorder_.lr=call.lr;
        for(auto w:ring_ranges_){s.push_value(capture::Op::lifetime,recorder_.memory.physical_lifetime(w.address,w.length));recorder_.writer(w.address,w.length,w.generation,s);}ring_ranges_.clear();
    }
    Event event{{pc,call.lr},a,result,call.resource,call.depth,uint32_t(call.shader.size())};
    if(call.shader.empty())s.push_value(pc==0x827FBFB8?capture::Op::ring_finish:capture::Op::observer,event);
    else {
        std::vector<std::byte> bytes(sizeof(event)+call.shader.size());std::memcpy(bytes.data(),&event,sizeof(event));std::memcpy(bytes.data()+sizeof(event),call.shader.data(),call.shader.size());
        s.push(capture::Op::observer,0,0,bytes);
    }
    queue(std::move(s));if(pc==0x827FBFB8)flush();
}
}
