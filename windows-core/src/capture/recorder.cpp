// SPDX-License-Identifier: GPL-3.0-or-later
#include "recorder.h"
#include "timing.h"
#include <optional>
#include "../diagnostics.h"
#include <algorithm>
#include <bit>
#include <future>
#include <mutex>
#include <string>
#include <xxhash.h>

namespace core::capture {
namespace {
void need(bool ok,const char* why) {if(!ok)throw std::runtime_error(why);}
void merge(std::vector<std::pair<uint32_t,uint32_t>>& ranges,uint32_t first,uint32_t last) {
    if(first==last)return;
    auto at=std::lower_bound(ranges.begin(),ranges.end(),first,[](auto r,uint32_t n){return r.second<n;});
    auto end=at;while(end!=ranges.end() && end->first<=last){first=std::min(first,end->first);last=std::max(last,end->second);++end;}
    at=ranges.erase(at,end);ranges.insert(at,{first,last});
}
void subtract(std::vector<std::pair<uint32_t,uint32_t>>& ranges,uint32_t first,uint32_t last) {
    if(first>=last)return;
    for(size_t i=0;i<ranges.size();) {
        const auto [a,b]=ranges[i];
        if(b<=first || a>=last){++i;continue;}
        if(a<first && b>last){ranges[i]={a,first};ranges.insert(ranges.begin()+i+1,{last,b});return;}
        if(a<first){ranges[i++]={a,first};continue;}
        if(b>last){ranges[i]={last,b};return;}
        ranges.erase(ranges.begin()+i);
    }
}
template<class Emit> constexpr void mask_slices(const Masks& dirty,Emit emit) {
    auto runs=[&](uint64_t mask,unsigned low,unsigned high,uint32_t base,uint32_t unit,Category category) {
        mask&=(UINT64_MAX>> (63-high)) & (UINT64_MAX<<low);
        while(mask) {
            const auto top=63u-unsigned(std::countl_zero(mask));
            const auto count=std::min(unsigned(std::countl_one(mask<<(63-top))),top-low+1);
            emit(base+unit*(high-top),unit*count,category);
            mask&=~((UINT64_MAX>>(64-count))<<(top-count+1));
        }
    };
    for(unsigned stage=0;stage<2;++stage)runs(dirty[stage],0,63,stage?6016:1920,64,Category::constants);
    runs(dirty[3],0,31,1152,24,Category::fetch);
    for(auto [low,high,base]:{std::array{0u,11u,10548u},std::array{12u,16u,10528u},
        std::array{21u,41u,10444u},std::array{42u,57u,10368u}})runs(dirty[2],low,high,base,4,Category::render);
    if(dirty[2]&(UINT64_C(1)<<19))emit(11992,4,Category::render);
    if(dirty[4]&(UINT64_C(1)<<56))emit(10112,160,Category::bools);
    runs(dirty[4],0,37,10680,4,Category::render);
    runs(dirty[4],38,45,10832,4,Category::render);
    runs(dirty[4],49,54,10272,16,Category::render);
    runs(dirty[3],34,54,10596,4,Category::render);
}
struct ReaderCoverage {std::array<std::pair<uint32_t,uint32_t>,8> ranges{};unsigned count=0;};
const ReaderCoverage& reader_coverage() {
    static constexpr auto coverage=[] {
        std::array<bool,(device_size+63)/64> chunks{};Masks all{};all.fill(UINT64_MAX);
        mask_slices(all,[&](uint32_t at,uint32_t n,Category){for(auto i=at/64;i<=(at+n-1)/64;++i)chunks[i]=true;});
        ReaderCoverage out;
        for(size_t i=0;i<chunks.size();) {
            if(!chunks[i]){++i;continue;}
            const auto first=i;while(i<chunks.size() && chunks[i] && i-first<64)++i;
            out.ranges.at(out.count++)={uint32_t(first*64),uint32_t(std::min<size_t>(i*64,device_size)-first*64)};
        }
        return out;
    }();return coverage;
}
uint8_t reader_segments(const Masks& before,const Masks& after) {
    Masks changed;for(unsigned i=0;i<5;++i)changed[i]=before[i]^after[i];
    uint8_t result=0;const auto& coverage=reader_coverage();
    mask_slices(changed,[&](uint32_t at,uint32_t n,Category){for(unsigned i=0;i<coverage.count;++i) {
        const auto [first,length]=coverage.ranges[i];if(at<first+length && at+n>first)result|=uint8_t(1u<<i);
    }});return result;
}
uint8_t reader_pending(const MaskView& masks) {
    for(const auto& reader:masks.readers)if(reader.opaque)return uint8_t((1u<<reader_coverage().count)-1);
    return 0;
}

}
Masks load_masks(std::span<const std::byte> bytes) {
    need(bytes.size()>=40,"short dirty masks");Masks out;
    for(size_t i=0;i<5;++i){uint64_t v;std::memcpy(&v,bytes.data()+8*i,8);out[i]=__builtin_bswap64(v);}return out;
}
void store_masks(std::span<std::byte> bytes,const Masks& masks) {
    need(bytes.size()>=40,"short dirty masks");
    for(size_t i=0;i<5;++i){const auto v=__builtin_bswap64(masks[i]);std::memcpy(bytes.data()+8*i,&v,8);}
}
Masks MaskView::draw(Masks& device) {
    if(!readers.empty() && thread!=std::this_thread::get_id())throw std::runtime_error("concurrent draw and guest mask reader");
    if(readers.empty()) {
        for(size_t i=0;i<5;++i){guest[i]|=device[i];reference[i]|=device[i];}
        auto dirty=pending;for(size_t i=0;i<5;++i)dirty[i]|=device[i];pending={};device={};return dirty;
    }
    auto dirty=pending;
    for(size_t i=0;i<5;++i)dirty[i]|=device[i]&~readers.front().entry[i];
    guest=reference=device;pending={};
    // A nested host draw consumed these bits; exits must not replay them.
    for(auto& reader:readers)for(size_t i=0;i<5;++i){reader.saved[i]=0;reader.entry[i]|=device[i];}
    return dirty;
}
bool MaskView::enter(Masks& device) {
    if(!readers.empty() && thread!=std::this_thread::get_id())throw std::runtime_error("concurrent guest mask readers");
    auto saved=pending;
    if(readers.empty())for(size_t i=0;i<5;++i){saved[i]|=device[i];reference[i]|=device[i];device[i]|=guest[i];}
    else reference=device;
    const bool mismatch=device!=reference;pending=saved;readers.push_back({saved,device});thread=std::this_thread::get_id();return mismatch;
}
bool MaskView::leave(Masks& device) {
    need(!readers.empty() && thread==std::this_thread::get_id(),"unbalanced guest mask reader");
    const auto entry=readers.back();readers.pop_back();const bool wrote=device!=entry.entry;
    guest=reference=device;
    for(size_t i=0;i<5;++i)pending[i]|=entry.saved[i]|(device[i]&~entry.entry[i]);
    // Saved recorder bits may have been cleared by the guest; keep them off the physical guest view.
    if(readers.empty())device={};
    return wrote;
}
bool mask_reader(uint32_t pc) {
    switch(pc) {
    case 0x824EBB00:case 0x824EBD08:case 0x82503C78:case 0x82504318:
    case 0x824F4DC8:case 0x824F6620:case 0x824F9758:case 0x824F99B8:
    case 0x824FCE08:case 0x82502CB8:case 0x82504B88:
    case 0x824E9368:case 0x824F4750:case 0x824F8038:case 0x824F8328:
    case 0x827918B0:case 0x827AAA98:case 0x827AD510:return true;
    default:return false;
    }
}
#if CORE_CAPTURE_MODE >= 2
std::string volume_fields(const std::array<Volume,size_t(Category::count)>& volume) {
    std::string out;
    for(size_t i=0;i<volume.size();++i) {
        out+=" record_"+std::string(category_names[i])+"_bytes="+std::to_string(volume[i].bytes);
        out+=" record_"+std::string(category_names[i])+"_commands="+std::to_string(volume[i].commands);
    }
    return out;
}
#endif
namespace {
using Payload=decltype(Stream::data);
struct PayloadPool {
    std::mutex mutex;
    std::map<size_t,std::vector<Payload>> free;
    core::live::BurstHighWater burst;
    uint64_t epoch=0;
    size_t burst_target(size_t size) {std::lock_guard lock(mutex);burst.observe(epoch,size);return burst.target(epoch);}
    void end_frame() {std::lock_guard lock(mutex);++epoch;}
    Payload take(size_t size) {
        std::lock_guard lock(mutex);auto found=free.find(size);
        if(found==free.end() || found->second.empty())return {};
        auto data=std::move(found->second.back());found->second.pop_back();return data;
    }
    void put(Payload&& data) {
        if(!data.capacity())return;
        data.clear();std::lock_guard lock(mutex);free[data.capacity()].push_back(std::move(data));
    }
};
PayloadPool& payload_pool(){static PayloadPool pool;return pool;}
}
void Stream::recycle_payload() {
    need(!in_flight && data.empty(),"L4E recycle of live payload");
    if((core::live::l4e_flags()&core::live::l4e_stream_pool) && data.capacity()>=(1u<<20))payload_pool().put(std::move(data));
}
void Stream::end_frame() {payload_pool().end_frame();}
void Stream::observe_burst() const {
    // The final size of a multi-MB stream sets the next burst's single growth target.
    if((core::live::l4e_flags()&core::live::l4e_stream_pool) && (core::live::tail1_flags()&core::live::tail1_presize))payload_pool().burst_target(data.size());
}
void Stream::reserve_payload(size_t size) {
    need(!in_flight,"L4E reserve of in-flight stream");
    need(size<=UINT32_MAX,"recorder payload offset overflow");
    if(size<=data.capacity())return;
    if(core::live::l4e_flags()&core::live::l4e_stream_pool) {
        size_t want=size;
        // T1: a stream that already holds bytes and passes the pooled size is a burst; jump straight to the largest
        // recent burst so a multi-MB frame grows (and copies its prefix) once instead of once per doubling.
        if((core::live::tail1_flags()&core::live::tail1_presize) && !data.empty() && size>=(1u<<20)) {
            // Bounded: a loading burst (tens of MB) must not turn every later 1 MB growth into a huge cold class.
            want=std::max(size,std::min({payload_pool().burst_target(size),size*8,core::live::burst_cap}));
            if(want>size)++presized;
        }
        want=std::min<size_t>(std::max(want,size),UINT32_MAX);
        size_t capacity=64u<<10;while(capacity<want)capacity*=2;
        auto next=payload_pool().take(capacity);
        if(!next.capacity() && core::live::tail1_trace())
            core::diagnostic_log("TAIL1 grow capacity=%zu size=%zu held=%zu old_capacity=%zu\n",capacity,size,data.size(),data.capacity());
        if(!next.capacity()) {
            // shortcut: cold classes wait for a worker; prewarm if the gate finds cold-allocation stalls.
            // T1: a cold small class usually means a new batch stream; prepare a few spares in the same trip.
            const unsigned spares=(core::live::tail1_flags()&core::live::tail1_presize) && capacity<(1u<<20)?core::live::small_spares:0;
            next=std::async(std::launch::async,[capacity,spares] {
                const auto prepare=[capacity] {
                    Payload fresh;fresh.resize(capacity);
                    for(size_t at=0;at<capacity;at+=4096)*reinterpret_cast<volatile std::byte*>(fresh.data()+at)=std::byte{};
                    fresh.clear();return fresh;
                };
                for(unsigned i=0;i<spares;++i)payload_pool().put(prepare());
                return prepare();
            }).get();++grows;
        }
        next.resize(data.size());if(!data.empty())std::memcpy(next.data(),data.data(),data.size());data.swap(next);
        payload_pool().put(std::move(next));return;
    }
    ++grows;
}
void Stream::push(Op type,uint32_t address,uint64_t value,std::span<const std::byte> bytes,Category category) {
    need(!in_flight,"L4C push into in-flight stream");
#if CORE_CAPTURE_MODE >= 2
    std::optional<StageTimer> timer;if(profile)timer.emplace(append_ms);
#endif
    need(data.size()<=UINT32_MAX && bytes.size()<=UINT32_MAX-data.size(),"recorder payload offset overflow");
    reserve_payload(data.size()+bytes.size());
    const auto offset=uint32_t(data.size());const auto count=commands.size();commands.resize(count+1);
    try{data.insert(data.end(),bytes.begin(),bytes.end());}catch(...){commands.resize(count);throw;}
    commands[count]={type,offset,uint32_t(bytes.size()),address,value};
#if CORE_CAPTURE_MODE >= 2
    if(profile) {
    if(category==Category::control && (type==Op::mapping || type==Op::lifetime || type==Op::inputs || type==Op::bytes))category=Category::inputs;
    auto& v=volume[size_t(category)];v.bytes+=bytes.size()+sizeof(Command);++v.commands;
    }
#endif
}
std::span<std::byte> Stream::push_uninitialized(Op type,uint32_t address,uint64_t value,uint32_t length,Category category) {
#if CORE_CAPTURE_MODE >= 2
    std::optional<StageTimer> timer;if(profile)timer.emplace(append_ms);
#endif
    need(!in_flight,"L4C push into in-flight stream");
    need(data.size()<=UINT32_MAX && length<=UINT32_MAX-data.size(),"recorder payload offset overflow");
    reserve_payload(data.size()+length);
    const auto offset=uint32_t(data.size());const auto count=commands.size();commands.resize(count+1);
    try{data.resize(size_t(offset)+length);}catch(...){commands.resize(count);throw;}
    commands[count]={type,offset,length,address,value};
#if CORE_CAPTURE_MODE >= 2
    if(profile) {
        if(category==Category::control && (type==Op::mapping || type==Op::lifetime || type==Op::inputs || type==Op::bytes))category=Category::inputs;
        auto& v=volume[size_t(category)];v.bytes+=length+sizeof(Command);++v.commands;
    }
#endif
    return std::span(data).subspan(offset,length);
}
void Stream::append(const Stream& other) {
    need(!in_flight,"L4C append into in-flight stream");
    if(other.commands.empty() && other.data.empty())return;
#if CORE_CAPTURE_MODE >= 2
    std::optional<StageTimer> timer;if(profile)timer.emplace(append_ms);
#endif
    need(data.size()<=UINT32_MAX && other.data.size()<=UINT32_MAX-data.size(),"recorder payload offset overflow");
    reserve_payload(data.size()+other.data.size());grows+=other.grows;presized+=other.presized;
    const auto offset=uint32_t(data.size());const auto count=commands.size();commands.resize(count+other.commands.size());
    try{data.insert(data.end(),other.data.begin(),other.data.end());}catch(...){commands.resize(count);throw;}
    for(size_t i=0;i<other.commands.size();++i){auto c=other.commands[i];c.offset+=offset;commands[count+i]=c;}
#if CORE_CAPTURE_MODE >= 2
    if(profile)for(size_t i=0;i<volume.size();++i){volume[i].bytes+=other.volume[i].bytes;volume[i].commands+=other.volume[i].commands;}
#endif
}
void Stream::device(uint32_t address,std::span<const std::byte> input,std::span<const DeviceSlice> slices) {
    need(!in_flight,"L4C device into in-flight stream");
    if(slices.empty())return;
#if CORE_CAPTURE_MODE >= 2
    std::optional<StageTimer> timer;if(profile)timer.emplace(append_ms);
#endif
    need(data.size()<=UINT32_MAX,"recorder payload offset overflow");size_t size=0;
    for(auto slice:slices){need(slice.offset<=input.size() && slice.length<=input.size()-slice.offset,"invalid device slice");
        need(slice.length<=UINT32_MAX-data.size()-size,"recorder payload offset overflow");size+=slice.length;}
    const auto command_begin=commands.size(),data_begin=data.size();
    reserve_payload(data_begin+size);
    commands.resize(command_begin+slices.size());
    try{data.resize(data_begin+size);}catch(...){commands.resize(command_begin);throw;}
    if(!(core::live::l4c_config().flags&core::live::l4c_direct_snapshot) && !(core::live::l4e_flags()&core::live::l4e_stream_pool))std::fill(data.begin()+data_begin,data.end(),std::byte{});
    auto at=data_begin;
    for(size_t i=0;i<slices.size();++i) {
        const auto slice=slices[i];std::memcpy(data.data()+at,input.data()+slice.offset,slice.length);
        commands[command_begin+i]={Op::device,uint32_t(at),slice.length,slice.offset,address};at+=slice.length;
#if CORE_CAPTURE_MODE >= 2
        if(profile){auto& v=volume[size_t(slice.category)];v.bytes+=sizeof(Command)+slice.length;++v.commands;}
#endif
    }
}
std::span<const std::byte> Stream::payload(const Command& c) const {
    need(c.offset<=data.size() && c.length<=data.size()-c.offset,"invalid recorder payload");return std::span(data).subspan(c.offset,c.length);
}
void RecordedMemory::bytes(uint32_t address,std::span<const std::byte> bytes) {GuestMemory::validate(address,bytes.size());ranges_.emplace_back(address,bytes);}
void RecordedMemory::lifetime(PhysicalLifetime life) {lives_[life.address]=life;}
void RecordedMemory::mapping(uint64_t value) {if(mapping_!=value){mapping_=value;lives_.clear();}}
std::span<const std::byte> RecordedMemory::view(uint32_t address,uint32_t size) const {
    for(auto it=ranges_.rbegin();it!=ranges_.rend();++it)if(address>=it->first && uint64_t(address)+size<=uint64_t(it->first)+it->second.size())return it->second.subspan(address-it->first,size);
    throw std::runtime_error("decoder input range missing");
}
bool RecordedMemory::is_committed(uint32_t address,uint64_t size) const {
    if(size>UINT32_MAX)return false;
    for(auto it=ranges_.rbegin();it!=ranges_.rend();++it)if(address>=it->first && uint64_t(address)+size<=uint64_t(it->first)+it->second.size())return true;
    return size==0;
}
void RecordedMemory::read(uint32_t address,void* dest,uint64_t size) const {
    need(size<=UINT32_MAX,"decoder range wraps");const auto input=view(address,uint32_t(size));std::memcpy(dest,input.data(),size_t(size));
}
bool RecordedMemory::try_physical_lifetime(uint32_t address,uint32_t size,PhysicalLifetime& life) const {
    auto it=lives_.upper_bound(address);if(it==lives_.begin())return false;--it;
    const auto& v=it->second;if(address<v.address || uint64_t(address)+size>uint64_t(v.address)+v.size)return false;life=v;return true;
}
RecordedMemory::PhysicalLifetime RecordedMemory::physical_lifetime(uint32_t address,uint32_t size) const {
    PhysicalLifetime life{};need(try_physical_lifetime(address,size,life),"recorded physical lifetime missing");return life;
}
std::span<const std::byte> Recorder::copy(uint32_t address,uint32_t size,Category category) {
    core::live::RecScope phase(clock,core::live::RecPhase::copy);
    need(memory.is_committed(address,size),"unmapped recorder bytes");
    const auto input=std::as_bytes(std::span(memory.base()+address,size));
    {core::live::RecScope push(clock,core::live::RecPhase::push);stream.push(Op::bytes,address,0,input,category);}
    if(production_ && (core::live::l4c_config().flags&core::live::l4c_counters)) {
        if(category==Category::up)recording.rec_bytes_up+=size;else recording.rec_bytes_inputs+=size;
    }
    return input;
}
void Recorder::lifetime(GuestMemory::PhysicalLifetime life) {
    // A Lock needs its lifetime re-emitted on mapping changes before its first byte read.
    physical(life).announced=true;
}
void Recorder::sync_mapping() {
    const auto current=memory.mapping_generation();if(current==mapping_)return;
    // B10: address 1 = pages were only added, so bytes already mapped did not change (0 = pages may have left).
    const auto removed=memory.unmap_generation();
    const bool added_only=production_ && removed==unmap_ && core::live::mapping_keep_enabled();
    mapping_=current;unmap_=removed;
    sent_hash_.clear();
    stream.push(Op::mapping,added_only?1:0,current);
    last_physical_=0;
    std::erase_if(physical_,[&](auto& p) {
        GuestMemory::PhysicalLifetime life{};
        if(!memory.try_physical_lifetime(p.life.address,p.life.size,life) || life.generation!=p.life.generation)return true;
        stream.push_value(Op::lifetime,life);p.announced=true;return false;
    });
}
Recorder::Physical& Recorder::physical(GuestMemory::PhysicalLifetime life) {
    if(last_physical_<physical_.size() && physical_[last_physical_].life.generation==life.generation)return physical_[last_physical_];
    auto it=std::lower_bound(physical_.begin(),physical_.end(),life.generation,[](const auto& p,uint64_t gen){return p.life.generation<gen;});
    if(it==physical_.end() || it->life.generation!=life.generation)it=physical_.insert(it,Physical{life,{},{},{}});
    last_physical_=size_t(it-physical_.begin());return *it;
}
void Recorder::physical(uint32_t address,uint32_t size) {
    GuestMemory::PhysicalLifetime life{};if(memory.try_physical_lifetime(address,size,life))physical(address,size,life);
}
void Recorder::physical(uint32_t address,uint32_t size,GuestMemory::PhysicalLifetime life) {
    core::live::RecScope phase(clock,core::live::RecPhase::plan);
    GuestMemory::validate(address,size);need(uint64_t(address)+size<=UINT32_MAX,"resource range end overflows recorder");
    need(address>=life.address && uint64_t(address)+size<=uint64_t(life.address)+life.size,"physical input exceeds lifetime");
    need(life.generation<=UINT64_MAX>>2,"resource generation exceeds command field");
    auto& p=physical(life);
    if(!p.announced){stream.push_value(Op::lifetime,life);p.announced=true;}
    if(memory.capture_changed(p.stamp,life.address,life.size,true,false))for(auto page:p.stamp.changed_pages)
        merge(p.dirty,uint32_t(std::max<uint64_t>(life.address,uint64_t(page)*4096)),uint32_t(std::min<uint64_t>(uint64_t(life.address)+life.size,uint64_t(page+1)*4096)));
    auto known=std::upper_bound(p.known.begin(),p.known.end(),address,[](uint32_t a,auto r){return a<r.first;});
    const bool covered=known!=p.known.begin() && std::prev(known)->second>=address+size;
    const auto changed=std::lower_bound(p.dirty.begin(),p.dirty.end(),address,[](auto r,uint32_t a){return r.second<=a;});
    auto emit=[&](uint32_t a,uint32_t b,uint32_t reason) {
        const auto& c=core::live::l4c_config();
        if(reason==2 && core::live::tail1_trace() && b-a>=4096)
            core::diagnostic_log("TAIL1 dirty frame=%llu address=%08X length=%u call=%08X+%u life=%08X+%u generation=%llu kind=%u slot=%u pc=%08X lr=%08X\n",
                frame,a,b-a,address,size,life.address,life.size,life.generation,kind,slot,pc,lr);
        if(production_ && (c.flags&core::live::l4c_hash_skip) && reason==2 && !hashing()) {
            // T2: hashing is paused; copying the whole span is always correct.
            if(c.flags&core::live::l4c_counters)for(uint32_t page=(a+4095)&~4095u;uint64_t(page)+4096<=b;page+=4096)++recording.rec_hash_skipped_pages;
            snapshot(a,b-a,life.generation,stream,Category::frame_poll,reason,kind);
        } else if(production_ && (c.flags&core::live::l4c_hash_skip) && reason==2) {
            // Only complete pages can match. Partial writes invalidate their page hash.
            uint32_t run=a;
            for(uint32_t page=(a+4095)&~4095u;uint64_t(page)+4096<=b;page+=4096) {
                const auto offset=uint32_t(uint64_t(page)-0xDFFFF000ull),index=offset/4096;
                // shortcut: 64-bit hashes can collide; replace equality with byte comparisons if the check gate finds divergence.
                const auto hash=XXH3_64bits(memory.base()+page,4096);
                if(c.flags&core::live::l4c_counters)++recording.rec_hash_pages;
                if(!sent_hash_.pages.empty() && hash && sent_hash_.pages[index]==hash) {
                    hash_policy_.hit();
                    if(run<page)snapshot(run,page-run,life.generation,stream,Category::frame_poll,reason,kind);
                    if(c.flags&core::live::l4c_counters)++recording.rec_hash_equal_pages;
                    const payload::Check unchanged{page,4096,kind,slot,pc,lr,hash};
                    stream.push(Op::check,0,3,std::as_bytes(std::span(&unchanged,1)));
                    run=page+4096;
                }
            }
            if(run<b)snapshot(run,b-run,life.generation,stream,Category::frame_poll,reason,kind);
        } else snapshot(a,b-a,life.generation,stream,reason==2?Category::frame_poll:Category::inputs,reason,kind);
    };
    if(covered && (changed==p.dirty.end() || changed->first>=address+size)) {
#if CORE_CAPTURE_MODE == 3
        if(!production_)emit(address,address+size,3);
#endif
        return;
    }
    // Initial spans and frame-polled dirtiness are copied without byte comparisons.
    missing_.clear();missing_.emplace_back(address,address+size);
    for(auto [a,b]:p.known)subtract(missing_,a,b);
    if((core::live::tail1_flags()&core::live::tail1_presize) && (core::live::l4e_flags()&core::live::l4e_stream_pool)) {
        // T1: the bytes this call emits are known up front; reserve them once instead of growing per run.
        uint64_t total=0;size_t runs=0;
        for(auto [a,b]:missing_){total+=b-a;++runs;}
        for(auto [a,b]:p.dirty){const auto first=std::max(a,address),last=std::min(b,address+size);if(first<last){total+=last-first;++runs;}}
        if(runs>1 && total+stream.data.size()>stream.data.capacity() && total<=UINT32_MAX-stream.data.size())stream.reserve_payload(stream.data.size()+size_t(total));
    }
    for(auto [a,b]:missing_){emit(a,b,1);subtract(p.dirty,a,b);}
    for(auto [a,b]:p.dirty) {
        const auto first=std::max(a,address),last=std::min(b,address+size);
        if(first<last)emit(first,last,2);
    }
#if CORE_CAPTURE_MODE == 3
    if(!production_)emit(address,address+size,3);
#endif
    merge(p.known,address,address+size);subtract(p.dirty,address,address+size);
    if(!p.known.empty())memory.capture_track(p.known.front().first,p.known.back().second-p.known.front().first);
}
bool Recorder::needs_copy(uint32_t address,uint32_t size,GuestMemory::PhysicalLifetime life) {
    if(!size)return false;
    auto& p=physical(life);
    if(memory.capture_changed(p.stamp,life.address,life.size,true,false))for(auto page:p.stamp.changed_pages)
        merge(p.dirty,uint32_t(std::max<uint64_t>(life.address,uint64_t(page)*4096)),uint32_t(std::min<uint64_t>(uint64_t(life.address)+life.size,uint64_t(page+1)*4096)));
    const auto known=std::upper_bound(p.known.begin(),p.known.end(),address,[](uint32_t a,auto r){return a<r.first;});
    if(known==p.known.begin() || std::prev(known)->second<uint64_t(address)+size)return true;
    const auto dirty=std::lower_bound(p.dirty.begin(),p.dirty.end(),address,[](auto r,uint32_t a){return r.second<=a;});
    return dirty!=p.dirty.end() && dirty->first<uint64_t(address)+size;
}
uint64_t Recorder::pending_bytes(uint32_t address,uint32_t length,GuestMemory::PhysicalLifetime life) {
    if(!needs_copy(address,length,life))return 0;
    const auto& p=physical(life);uint64_t bytes=length;
    for(auto [a,b]:p.known) {
        a=std::max(a,address);b=uint32_t(std::min(uint64_t(b),uint64_t(address)+length));if(a>=b)continue;
        bytes-=b-a;
        auto dirty=std::lower_bound(p.dirty.begin(),p.dirty.end(),a,[](auto r,uint32_t at){return r.second<=at;});
        for(;dirty!=p.dirty.end() && dirty->first<b;++dirty)bytes+=std::min(b,dirty->second)-std::max(a,dirty->first);
    }
    return bytes;
}
bool Recorder::hashing() {
    return !(core::live::tail1_flags()&core::live::tail1_hash_adaptive) || hash_policy_.active(frame);
}
void Recorder::sent(uint32_t address,std::span<const std::byte> bytes) {
    if(!production_ || !(core::live::l4c_config().flags&core::live::l4c_hash_skip) || bytes.empty())return;
    const auto offset=uint32_t(uint64_t(address)-0xDFFFF000ull);
    if(sent_hash_.pages.empty())sent_hash_.pages.resize((512u<<20)/4096);
    sent_hash_.invalidate(offset,uint32_t(bytes.size()));
    if(!hashing()) {
        // T2: overwritten pages lose their old hash (invalidate above) but get no new one, so no later skip.
        if(core::live::l4c_config().flags&core::live::l4c_counters)
            for(uint32_t at=(4096-(offset&4095))&4095;uint64_t(at)+4096<=bytes.size();at+=4096)++recording.rec_hash_skipped_pages;
        return;
    }
    for(uint32_t at=(4096-(offset&4095))&4095;uint64_t(at)+4096<=bytes.size();at+=4096)
        sent_hash_.pages[(offset+at)/4096]=XXH3_64bits(bytes.data()+at,4096);
}
void Recorder::snapshot(uint32_t address,uint32_t length,uint64_t generation,Stream& out,Category category,uint32_t reason,uint32_t input_kind) {
    core::live::RecScope phase(input_kind==2?nullptr:clock,core::live::RecPhase::copy);
    const auto& c=core::live::l4c_config();
    if(production_ && (c.flags&core::live::l4c_direct_snapshot)) {
        const auto count=out.commands.size(),size=out.data.size();
        std::span<std::byte> dest;
        {core::live::RecScope push(input_kind==2?nullptr:clock,core::live::RecPhase::push);dest=out.push_uninitialized(Op::bytes,address,(generation<<2)|reason,length,category);}
        try {
            memory.snapshot_physical(address,length,generation,dest.data());
            if(c.check){std::vector<std::byte> check(length);memory.read(address,check.data(),length);need(!std::memcmp(check.data(),dest.data(),length),"L4C direct snapshot differs from guest");}
        }catch(...){out.commands.resize(count);out.data.resize(size);throw;}
    } else {
        // Foreign completions have their own scratch; the graphics producer owns snapshot_.
        if(input_kind==2){thread_local std::vector<std::byte> owned;memory.snapshot_physical(address,length,generation,owned);out.push(Op::bytes,address,(generation<<2)|reason,owned,category);}
        else {memory.snapshot_physical(address,length,generation,snapshot_);out.push(Op::bytes,address,(generation<<2)|reason,snapshot_,category);}
    }
    if(&out==&stream)sent(address,out.payload(out.commands.back()));
    if(production_ && (c.flags&core::live::l4c_counters)) {
        if(input_kind==2)recording.rec_bytes_writer+=length;
        else {if(reason==2)recording.rec_bytes_dirty+=length;else recording.rec_bytes_missing+=length;
            if(input_kind==1)recording.rec_bytes_index+=length;else recording.rec_bytes_vertex+=length;}
        if(c.big_emit_bytes && length>c.big_emit_bytes) {
            static std::atomic<uint64_t> logs{0};const auto n=++logs;
            if(n<=64 || n%50==0)core::diagnostic_log("LIVE big_emit frame=%llu reason=%u kind=%s address=%08X length=%u pc=%08X lr=%08X slot=%u\n",frame,reason,input_kind==2?"writer":input_kind==1?"index":"vertex",address,length,pc,lr,slot);
        }
    }
}
void Recorder::writer(uint32_t address,uint32_t length,uint64_t generation,Stream& out) {
    need(generation<=UINT64_MAX>>2,"writer generation exceeds command field");
    const auto life=memory.physical_lifetime(address,length);
    need(life.generation==generation,"writer allocation was freed/reused");
    const bool clean=production_ && (core::live::l4e_flags()&core::live::l4e_writer_clean);
    if(core::live::tail1_trace())core::diagnostic_log("TAIL1 writer frame=%llu address=%08X length=%u life=%08X+%u generation=%llu pc=%08X lr=%08X\n",
        frame,address,length,life.address,life.size,life.generation,pc,lr);
    // T3: the guest's own stores into a partial head/tail page keep that page's write-watch bit set, so the next
    // frame poll re-dirtied the whole page, including the bytes just sent. Widen the snapshot to a whole edge page
    // when the page lies inside the lifetime and its bytes outside the writer range were already sent (known):
    // the page bit is reset BEFORE the copy like interior pages, every byte of it is sent current, and any later
    // store stays watched. Never-sent bytes (possibly GPU-only data) and pages straddling the lifetime stay as before.
    uint64_t begin=address,finish=uint64_t(address)+length;
    if(clean && (core::live::tail1_flags()&core::live::tail1_writer_edges) && length) {
        const auto& known=physical(life).known;
        const auto sent=[&](uint64_t a,uint64_t b) {
            auto it=std::upper_bound(known.begin(),known.end(),uint32_t(a),[](uint32_t x,auto r){return x<r.first;});
            return it!=known.begin() && std::prev(it)->second>=b;
        };
        const uint64_t life_end=uint64_t(life.address)+life.size,head=begin&~uint64_t(4095),tail=(finish+4095)&~uint64_t(4095);
        const auto fresh=[&](uint64_t page){return page!=widened_page_ || life.generation!=widened_generation_;};
        const bool widen_head=head<begin && head>=life.address && head+4096<=life_end && fresh(head) && sent(head,begin);
        const bool widen_tail=tail>finish && tail-4096>=life.address && tail<=life_end && fresh(tail-4096) && sent(finish,tail);
        if(widen_head){begin=head;widened_page_=head;widened_generation_=life.generation;}
        if(widen_tail){finish=tail;widened_page_=tail-4096;widened_generation_=life.generation;}
        recording.rec_writer_edge_pages+=unsigned(widen_head)+unsigned(widen_tail)-unsigned(widen_head && widen_tail && head==tail-4096);
        recording.rec_writer_edge_bytes+=(address-begin)+(finish-(uint64_t(address)+length));
    }
    const auto from=uint32_t(begin),count=uint32_t(finish-begin);
    if(clean) {
        memory.capture_track(from,count);
        const auto first=(begin+4095)&~uint64_t(4095),end=finish&~uint64_t(4095);
        // Publish old writes to every observer, then reset BEFORE copying; later stores remain watched.
        if(first<end){memory.capture_poll(uint32_t(first),uint32_t(end-first));recording.rec_writer_pages_cleared+=(end-first)/4096;}
        needs_copy(life.address,life.size,life);
    }
    snapshot(from,count,generation,out,Category::writer,1,2);
    if(clean || &out==&stream) {
        auto& p=physical(life);
        merge(p.known,from,from+count);subtract(p.dirty,from,from+count);
        if(!p.known.empty())memory.capture_track(p.known.front().first,p.known.back().second-p.known.front().first);
    }
}
void Recorder::completed(GuestMemory::PhysicalLifetime life,uint32_t address,uint32_t length) {
    auto& p=physical(life);
    if(memory.capture_changed(p.stamp,life.address,life.size,true,false))for(auto page:p.stamp.changed_pages)
        merge(p.dirty,uint32_t(std::max<uint64_t>(life.address,uint64_t(page)*4096)),uint32_t(std::min<uint64_t>(uint64_t(life.address)+life.size,uint64_t(page+1)*4096)));
    merge(p.known,address,address+length);
    // writer() already retired the pre-snapshot epochs; drain must retain any later poll's writes.
    if(!production_ || !(core::live::l4e_flags()&core::live::l4e_writer_clean))subtract(p.dirty,address,address+length);
    if(!p.known.empty())memory.capture_track(p.known.front().first,p.known.back().second-p.known.front().first);
}
uint64_t Recorder::poll() {widened_page_=UINT64_MAX;return memory.capture_end_frame();}
void Recorder::reader_enter(uint32_t address,uint32_t pc) {
    need(memory.is_committed(address,40),"unmapped mask reader device");auto bytes=std::as_writable_bytes(std::span(memory.base()+address,40));
    auto masks=load_masks(bytes);auto& d=devices[address];guest_view_mismatch+=d.masks.enter(masks);
    // Only these pinned bodies are proven mask-only (R0c inventory); other W bodies can hide setters.
    d.masks.readers.back().opaque=pc!=0x824E9368 && pc!=0x82503C78;
    const auto pending=reader_pending(d.masks);
    d.reader_segments|=pending?pending:reader_segments(d.masks.guest,masks);store_masks(bytes,masks);
}
void Recorder::reader_leave(uint32_t address) {
    need(memory.is_committed(address,40),"mask reader device disappeared");auto bytes=std::as_writable_bytes(std::span(memory.base()+address,40));
    auto& d=devices.at(address);auto masks=load_masks(bytes);
    need(!d.masks.readers.empty(),"unbalanced guest mask reader");
    // shortcut: opaque W bodies need full coverage for invisible set/clear cycles; narrow after verified setter hooks.
    const auto pending=reader_pending(d.masks);
    d.reader_segments|=pending?pending:reader_segments(d.masks.readers.back().entry,masks);
    d.masks.leave(masks);store_masks(bytes,masks);++reader_exits;++total_reader_exits;
}
std::span<const std::byte> Recorder::device(uint32_t address,uint32_t pc,uint32_t lr) {
    core::live::RecScope phase(clock,core::live::RecPhase::device);
    need(memory.is_committed(address,device_size),"unmapped recorder device");
    auto input=std::as_writable_bytes(std::span(memory.base()+address,device_size));auto& d=devices[address];
    auto masks=load_masks(input);
    const auto dirty=d.masks.draw(masks);
#if CORE_CAPTURE_MODE == 3
    std::array<bool,device_size> claimed;
    if(!production_)claimed.fill(false);
#endif
    std::array<DeviceSlice,512> slices;size_t slice_count=0;
    auto emit=[&](uint32_t offset,uint32_t size,Category category) {
        need(slice_count<slices.size(),"device slice capacity exceeded");slices[slice_count++]={offset,size,category};
        std::copy_n(input.begin()+offset,size,d.shadow.begin()+offset);
#if CORE_CAPTURE_MODE == 3
        if(!production_)std::fill_n(claimed.begin()+offset,size,true);
#endif
    };
    if(!d.initialized)emit(40,device_size-40,Category::baseline);
    else {
        mask_slices(dirty,emit);
        const auto& coverage=reader_coverage();
        unsigned pending=d.reader_segments;
        pending|=reader_pending(d.masks);
        while(pending) {
            const auto segment=unsigned(std::countr_zero(pending));pending&=pending-1;
            const auto [at,n]=coverage.ranges[segment];
            if(!std::memcmp(input.data()+at,d.shadow.data()+at,n))continue;
            for(uint32_t offset=at;offset<at+n;offset+=64) {
                const auto length=std::min(64u,at+n-offset);
                if(std::memcmp(input.data()+offset,d.shadow.data()+offset,length))emit(offset,length,Category::reader_update);
            }
        }
        auto compare=[&](uint32_t at,uint32_t n,Category category){if(std::memcmp(input.data()+at,d.shadow.data()+at,n))emit(at,n,category);};
        for(auto [at,n]:{std::pair{12612,4},std::pair{12616,20},std::pair{12824,24},std::pair{12852,16},
            std::pair{12868,8},std::pair{12636,64},std::pair{12704,16},std::pair{12720,104},
            std::pair{10436,8},std::pair{10942,2},std::pair{12024,36},std::pair{13756,24},std::pair{13808,4}})compare(at,n,Category::step6);
        // shortcut: slots 0..4 bypass +24; replace this 120-byte hybrid only with a verified writer hook.
        for(unsigned slot=0;slot<5;++slot)compare(1152+24*slot,24,Category::hybrid);
    }
#if CORE_CAPTURE_MODE == 3
    if(!production_ && d.initialized)for(uint32_t at=40;at<device_size;++at) {
        if((at>=48 && at<60) || (at>=10908 && at<10916) || claimed[at] || input[at]==d.shadow[at])continue;
        ++dirty_misses;++total_dirty_misses;++miss_offsets_[at&~3u];
        if(logged_<8){++logged_;core::diagnostic_log("S2_DIRTY_MISS frame=%llu sequence=%llu pc=0x%08X lr=0x%08X offset=%u length=1 old=%u new=%u\n",frame,sequence,pc,lr,at,uint8_t(d.shadow[at]),uint8_t(input[at]));}
    }
#endif
    {core::live::RecScope push(clock,core::live::RecPhase::push);stream.device(address,input,std::span(slices).first(slice_count));}
    if(production_ && (core::live::l4c_config().flags&core::live::l4c_counters))for(auto slice:std::span(slices).first(slice_count))recording.rec_bytes_device+=slice.length;
    d.initialized=true;d.reader_segments=0;store_masks(input,masks);return input;
}
void Recorder::account(size_t command_begin,size_t byte_begin) {
    const auto n=stream.commands.size()-command_begin,b=stream.data.size()-byte_begin+n*sizeof(Command);
    commands+=n;bytes+=b;total_commands+=n;total_bytes+=b;
#if CORE_CAPTURE_MODE >= 2
    for(size_t i=0;i<total_volume.size();++i) {
        total_volume[i].bytes+=stream.volume[i].bytes-accounted_volume[i].bytes;
        total_volume[i].commands+=stream.volume[i].commands-accounted_volume[i].commands;
    }
    accounted_volume=stream.volume;
#endif
}
void Recorder::reset_frame() {
#if CORE_CAPTURE_MODE == 3
    if(!miss_offsets_.empty()) {
        std::string offsets;for(auto [offset,count]:miss_offsets_){if(!offsets.empty())offsets+=",";offsets+=std::to_string(offset)+":"+std::to_string(count);}
        core::diagnostic_log("S2_DIRTY_OFFSETS frame=%llu offsets=%s\n",frame,offsets.c_str());miss_offsets_.clear();
    }
#endif
    stream.reset();bytes=commands=dirty_misses=0;
#if CORE_CAPTURE_MODE >= 2
    accounted_volume={};
#endif
}
}
