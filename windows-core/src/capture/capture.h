// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "decoder.h"

namespace core::capture {
class Capture {
public:
    explicit Capture(GuestMemory& memory):recorder_(memory),decoder_(input_) {}
    ~Capture();
    void site(uint32_t pc,uint32_t lr) {decoder_.site(pc,lr);}
    Call enter(uint32_t,uint32_t,std::array<uint64_t,8>);
    void leave(const Call&,uint32_t);
    void lock(uint32_t,uint32_t,uint32_t);
    void constants(uint32_t);
    void draw(uint32_t,uint32_t,uint32_t,uint32_t,int32_t,bool,uint32_t=0,uint32_t=0,bool=false);
    void clear(uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint64_t,uint32_t);
    void resolve(uint32_t,std::array<uint32_t,8>,uint64_t,uint32_t,uint32_t);
    void end_frame(uint32_t);
    void callback(uint32_t,uint32_t,uint32_t);
    void failure(const char* why="explicit capture failure") noexcept;
    void report_summary() noexcept {decoder_.report_summary();}
    const Null& consumer() const {return decoder_.consumer();}
    Registry& registry();
    const c::RingSlot& last_packet() const {return decoder_.last_packet();}
    uint64_t failures() const {return decoder_.failures();}
    uint64_t decoder_guest_reads() const {return input_.decoder_guest_reads;}
    uint64_t dirty_misses() const {return recorder_.total_dirty_misses;}
#if CORE_CAPTURE_MODE >= 2
    uint64_t resource_compare_bytes() const {return decoder_.resource_compare_bytes();}
    void probe_window(uint64_t first,uint64_t last) {decoder_.race_first_=first;decoder_.race_last_=last;}
#endif
#if CORE_CAPTURE_MODE == 3
    uint64_t contract_violations() const {return decoder_.contract_violations();}
#endif
private:
    Recorder recorder_;
    RecordedMemory input_;
    Decoder decoder_;
    size_t consumed_=0;
    std::vector<InputRange> requests_;
#if CORE_CAPTURE_MODE >= 2
    std::atomic<double> observer_record_ms_{0};
#endif
    struct Write {uint32_t address,length;uint64_t generation;};
    ReservationLock mutex_;
    Stream pending_,draining_;
    std::map<uint32_t,std::vector<Write>> writers_;
    uint32_t ring_=0,ring_address_=0,ring_length_=0;
    uint64_t ring_generation_=0;
    std::vector<Write> ring_ranges_;
    bool owner() const {return decoder_.on_owner();}
    uint32_t word(uint32_t);
    void queue(Stream&&);
    void queue_locked(Stream&&);
    void physical(uint32_t,uint32_t);
    void physical_locked(uint32_t,uint32_t);
    void drain();
    void flush();
    void decode();
    void recycle();
    void inputs(uint32_t,std::span<const std::byte>,bool=false,uint32_t=0,uint32_t=0,bool=false,bool=true,uint32_t=31);
    std::span<const std::byte> device(uint32_t);
    void error();
    struct Timer;
    struct ObserverTimer;
};
}
