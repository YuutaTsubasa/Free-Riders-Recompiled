#include "guest_memory.h"
#include "guest_memory_fast.h"
#include <array>
#include <barrier>
#include <iostream>
#include <stdexcept>
#include <thread>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)

static void reuse_stack(GuestMemory& memory) {
    constexpr unsigned node_count=64, thread_count=4, iterations=100000;
    // Atomic links let stale pop readers inspect nodes while another thread reuses them.
    std::array<std::atomic<uint32_t>,node_count+1> next{};
    std::array<std::atomic<bool>,node_count+1> owned{};
    for (unsigned i=1;i<=node_count;++i) next[i]=i==node_count ? 0 : i+1;
    ReservationTable::Token token;
    memory.load_reserved(0x1800,8,token);
    CHECK(memory.store_conditional(0x1800,1,8,token));
    std::barrier start(thread_count);
    std::array<std::thread,thread_count> workers;
    for (auto& worker:workers) worker=std::thread([&] {
        ReservationTable::Token token;
        start.arrive_and_wait();
        for (unsigned i=0;i<iterations;++i) {
            uint64_t head;
            uint32_t node, link;
            do {
                head=memory.load_reserved(0x1800,8,token);
                node=uint32_t(head);
                CHECK(node && node<=node_count);
                link=next[node].load(std::memory_order_relaxed);
                CHECK(link<=node_count);
            } while (!memory.store_conditional(0x1800,((head>>32)+1)<<32 | link,8,token));
            CHECK(!owned[node].exchange(true));
            if (i%64==0) std::this_thread::yield();
            CHECK(owned[node].exchange(false));
            do {
                head=memory.load_reserved(0x1800,8,token);
                next[node].store(uint32_t(head),std::memory_order_relaxed);
            } while (!memory.store_conditional(0x1800,((head>>32)+1)<<32 | node,8,token));
        }
    });
    for (auto& worker:workers) worker.join();
    const auto head=memory.load_reserved(0x1800,8,token);
    CHECK(head>>32==uint64_t(thread_count)*iterations*2);
    std::array<bool,node_count+1> seen{};
    unsigned count=0;
    for (auto node=uint32_t(head);node;node=next[node].load()) {
        CHECK(node<=node_count && !seen[node] && !owned[node]);
        seen[node]=true;
        ++count;
    }
    CHECK(count==node_count);
}

#if CORE_MEMORY_BACKEND != CORE_MEMORY_BACKEND_MUTEX
// Plain stores sharing the reservation granule/stripe with lwarx/stwcx. traffic must neither be lost
// nor break the atomic counter, through the old scalar path and the fast inline path alike.
template<bool fast>
static void mixed_plain_stores(GuestMemory& memory) {
    constexpr unsigned atomic_threads=3, increments=300000, plain_stores=2000000;
    const uint32_t zero=0;
    memory.write(0x1000,&zero,4);
    std::barrier start(atomic_threads+1);
    std::array<std::thread,atomic_threads> workers;
    for (auto& worker:workers) worker=std::thread([&] {
        ReservationTable::Token token;
        start.arrive_and_wait();
        for (unsigned i=0;i<increments;++i) {
            uint64_t value;
            do { value=memory.load_reserved(0x1000,4,token); }
            while (!memory.store_conditional(0x1000,value+1,4,token));
        }
    });
    start.arrive_and_wait();
    for (uint32_t i=1;i<=plain_stores;++i) {
        const uint32_t address=i%2 ? 0x1004 : 0x107c; // same 128-byte granule as the counter
        if constexpr (fast) {
            core::fast::store_u32(memory.base(),address,i);
            CHECK(core::fast::load_u32(memory.base(),address)==i);
            core::fast::store_u16(memory.base(),0x107f,uint16_t(i)); // crosses into the next granule
            CHECK(core::fast::load_u16(memory.base(),0x107f)==uint16_t(i));
        } else {
            memory.store_scalar<uint32_t>(address,i);
            CHECK(memory.load_scalar<uint32_t>(address)==i);
            memory.store_scalar<uint16_t>(0x107f,uint16_t(i));
            CHECK(memory.load_scalar<uint16_t>(0x107f)==uint16_t(i));
        }
    }
    for (auto& worker:workers) worker.join();
    ReservationTable::Token token;
    CHECK(memory.load_reserved(0x1000,4,token)==uint64_t(atomic_threads)*increments);
}
#endif

int main() {
    GuestMemory memory;
    memory.commit(0x1000,4096);
    constexpr unsigned thread_count=4, increments=1000000;
    for (const unsigned width:{4u,8u}) {
        const uint64_t zero=0;
        memory.write(0x1000,&zero,width);
        std::barrier start(thread_count);
        std::array<std::thread,thread_count> workers;
        for (auto& worker:workers) worker=std::thread([&] {
            ReservationTable::Token token;
            start.arrive_and_wait();
            for (unsigned i=0;i<increments;++i) {
                uint64_t value;
                do { value=memory.load_reserved(0x1000,width,token); }
                while (!memory.store_conditional(0x1000,value+1,width,token));
            }
        });
        for (auto& worker:workers) worker.join();
        ReservationTable::Token token;
        CHECK(memory.load_reserved(0x1000,width,token)==uint64_t(thread_count)*increments);
    }
    reuse_stack(memory);
#if CORE_MEMORY_BACKEND != CORE_MEMORY_BACKEND_MUTEX
    mixed_plain_stores<false>(memory);
#endif
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_RAW || CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
    mixed_plain_stores<true>(memory);
#endif
    std::cout << "4-thread / 1000000 increments each / 32-bit and 64-bit reservations passed\n";
    std::cout << "4-thread / 100000 tagged push-pop pairs each / 64 reused nodes passed\n";
    std::cout << "3-thread reservations mixed with same-granule plain stores passed\n";
}
