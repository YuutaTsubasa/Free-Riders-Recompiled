// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "commands.h"
#include "../guest_memory.h"
#include "../live/l4c.h"
#include "../live/tail1.h"
#include <array>
#include <map>
#include <string>
#include <thread>

namespace core::capture {
using Masks=std::array<uint64_t,5>;
struct MaskView {
    struct Reader { Masks saved,entry;bool opaque=true; };
    Masks guest{},reference{},pending{};
    std::vector<Reader> readers;
    std::thread::id thread;
    Masks draw(Masks&);
    bool enter(Masks&);
    bool leave(Masks&);
};
constexpr uint32_t device_size=0x5E8C;
constexpr int render_offset(unsigned bit) {
    return bit<12?10548+4*(11-bit):bit<17?10528+4*(16-bit):
        bit>=21 && bit<42?10444+4*(41-bit):bit>=42 && bit<58?10368+4*(57-bit):-1;
}
bool mask_reader(uint32_t pc);
Masks load_masks(std::span<const std::byte>);
void store_masks(std::span<std::byte>,const Masks&);

enum class Category { constants,fetch,render,bools,step6,hybrid,up,writer,frame_poll,inputs,control,baseline,reader_update,reader_full,count };
constexpr std::array category_names{"constants","fetch","render","bools","step6","hybrid","up","writer","frame_poll","inputs","control","baseline","reader_update","reader_full"};
struct Volume {uint64_t bytes=0,commands=0;};
struct DeviceSlice {uint32_t offset,length;Category category;};
template<class T> struct DefaultInitAllocator : std::allocator<T> {
    using value_type=T;
    DefaultInitAllocator()=default;
    template<class U> DefaultInitAllocator(const DefaultInitAllocator<U>&) noexcept {}
    template<class U> struct rebind {using other=DefaultInitAllocator<U>;};
    template<class U> void construct(U* p){::new(static_cast<void*>(p)) U;}
    template<class U,class... A> void construct(U* p,A&&... a){std::construct_at(p,std::forward<A>(a)...);}
};
#if CORE_CAPTURE_MODE >= 2
std::string volume_fields(const std::array<Volume,size_t(Category::count)>&);
#endif
struct Stream {
    static constexpr size_t capacity=32u<<20; // Nominal frame size; owned vectors grow for loading bursts.
    std::vector<Command> commands;
    std::vector<std::byte,DefaultInitAllocator<std::byte>> data;
    uint64_t grows=0,presized=0;
    bool in_flight=false;
#if CORE_CAPTURE_MODE >= 2
    std::array<Volume,size_t(Category::count)> volume{};
    double append_ms=0;
    bool profile=true;
#endif
    void push(Op,uint32_t address=0,uint64_t value=0,std::span<const std::byte> bytes={},Category=Category::control);
    void reserve_payload(size_t);
    void recycle_payload();
    // TAIL1 T1: advances the burst high-water window once per recorded frame.
    static void end_frame();
    void observe_burst() const;
    std::span<std::byte> push_uninitialized(Op,uint32_t address,uint64_t value,uint32_t length,Category=Category::control);
    void append(const Stream&);
    void device(uint32_t,std::span<const std::byte>,std::span<const DeviceSlice>);
    template<class T> void push_value(Op op,const T& value) {push(op,0,0,std::as_bytes(std::span(&value,1)));}
    std::span<const std::byte> payload(const Command&) const;
    void reset() {if(in_flight)throw std::runtime_error("L4C reset of in-flight stream");if(data.size()>=(1u<<20))observe_burst();commands.clear();data.clear();grows=presized=0;
#if CORE_CAPTURE_MODE >= 2
        volume={};append_ms=0;
#endif
    }
};
struct InputRange {uint32_t address,length;bool physical=false;};
// The decoder has no GuestMemory reference or fallback. Missing input is a contract failure.
class RecordedMemory {
public:
    using PhysicalLifetime=GuestMemory::PhysicalLifetime;
    struct Update {uint32_t address;std::span<const std::byte> bytes;uint64_t generation;uint32_t reason;};
    std::vector<Update> updates;
    uint64_t decoder_guest_reads=0;
    void begin() {ranges_.clear();updates.clear();}
    void bytes(uint32_t,std::span<const std::byte>);
    void lifetime(PhysicalLifetime);
    void mapping(uint64_t);
    uint64_t mapping_generation() const {return mapping_;}
    bool is_committed(uint32_t,uint64_t) const;
    void read(uint32_t,void*,uint64_t) const;
    std::span<const std::byte> view(uint32_t,uint32_t) const;
    bool try_physical_lifetime(uint32_t,uint32_t,PhysicalLifetime&) const;
    PhysicalLifetime physical_lifetime(uint32_t,uint32_t) const;
private:
    uint64_t mapping_=UINT64_MAX;
    std::map<uint32_t,PhysicalLifetime> lives_;
    std::vector<std::pair<uint32_t,std::span<const std::byte>>> ranges_;
};
class Recorder {
public:
    struct Device {MaskView masks;std::array<std::byte,device_size> shadow{};uint8_t reader_segments=0;bool initialized=false;};
    explicit Recorder(GuestMemory& memory,bool production=false):memory(memory),production_(production) {
#if CORE_CAPTURE_MODE >= 2
        stream.profile=!production;
#endif
    }
    GuestMemory& memory;
    core::live::Recording recording;
    core::live::RecordingClock* clock=nullptr;
    uint32_t kind=0,slot=0,pc=0,lr=0;
    Stream stream;
    std::map<uint32_t,Device> devices;
    uint64_t frame=1,sequence=0;
    uint64_t dirty_misses=0,total_dirty_misses=0,guest_view_mismatch=0;
    uint64_t bytes=0,commands=0,total_bytes=0,total_commands=0;
    uint64_t reader_exits=0,total_reader_exits=0;
#if CORE_CAPTURE_MODE >= 2
    std::array<Volume,size_t(Category::count)> total_volume{},accounted_volume{};
#endif
    std::span<const std::byte> device(uint32_t,uint32_t pc,uint32_t lr);
    void reader_enter(uint32_t,uint32_t pc=0);
    void reader_leave(uint32_t);
    std::span<const std::byte> copy(uint32_t,uint32_t,Category=Category::inputs);
    void lifetime(GuestMemory::PhysicalLifetime);
    void physical(uint32_t,uint32_t);
    void physical(uint32_t,uint32_t,GuestMemory::PhysicalLifetime);
    bool needs_copy(uint32_t,uint32_t,GuestMemory::PhysicalLifetime);
    uint64_t pending_bytes(uint32_t,uint32_t,GuestMemory::PhysicalLifetime);
    void sent(uint32_t,std::span<const std::byte>);
    void writer(uint32_t,uint32_t,uint64_t,Stream&);
    void sync_mapping();
    uint64_t poll();
    void completed(GuestMemory::PhysicalLifetime,uint32_t,uint32_t);
    void reset_frame();
    void invalidate() {physical_.clear();sent_hash_.clear();mapping_=unmap_=UINT64_MAX;for(auto& [address,d]:devices)d.initialized=false;}
    void account(size_t command_begin,size_t byte_begin);
private:
    bool production_;
    core::live::SentHashes sent_hash_;
    core::live::HashPolicy hash_policy_;
    bool hashing();
    // T3: last edge page widened (reset and sent whole) since the frame poll, so adjacent ring ranges in that page
    // do not resend it. Skipping a widening only falls back to the unwidened behavior.
    uint64_t widened_page_=UINT64_MAX,widened_generation_=0;
    void snapshot(uint32_t,uint32_t,uint64_t,Stream&,Category,uint32_t reason,uint32_t kind);
    struct Physical {
        GuestMemory::PhysicalLifetime life;
        GuestMemory::CaptureStamp stamp;
        std::vector<std::pair<uint32_t,uint32_t>> known,dirty;
        bool announced=false;
    };
    std::vector<Physical> physical_;
    size_t last_physical_=0;
    Physical& physical(GuestMemory::PhysicalLifetime);
    std::vector<std::pair<uint32_t,uint32_t>> missing_;
    std::vector<std::byte> snapshot_;
    uint64_t mapping_=UINT64_MAX,unmap_=UINT64_MAX;
#if CORE_CAPTURE_MODE == 3
    unsigned logged_=0;
    std::map<uint32_t,uint64_t> miss_offsets_;
#endif
};
}
