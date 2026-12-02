#include "guest_memory.h"
#include "guest_memory_fast.h"
#include "guest_thread.h"
#include <Windows.h>
#include <barrier>
#include <iostream>
#include <random>
#include <stdexcept>
#include <thread>
#include <utility>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)

// Reference semantics: guest scalars are big-endian byte strings written through GuestMemory.
static void reference_store(GuestMemory& memory, uint32_t address, uint64_t value, unsigned width) {
    uint8_t bytes[8];
    for (unsigned i=0;i<width;++i) bytes[i]=uint8_t(value>>((width-1-i)*8));
    memory.write(address,bytes,width);
}
static uint64_t reference_load(GuestMemory& memory, uint32_t address, unsigned width) {
    uint8_t bytes[8];
    memory.read(address,bytes,width);
    uint64_t value=0;
    for (unsigned i=0;i<width;++i) value=(value<<8)|bytes[i];
    return value;
}
#if CORE_MEMORY_BACKEND != CORE_MEMORY_BACKEND_MUTEX
// The pre-CORE_FAST_MEMORY generated path (still the CORE_FAST_MEMORY=OFF path).
static void old_store(GuestMemory& memory, uint32_t address, uint64_t value, unsigned width) {
    switch (width) {
    case 1: memory.store_scalar<uint8_t>(address,uint8_t(value)); break;
    case 2: memory.store_scalar<uint16_t>(address,uint16_t(value)); break;
    case 4: memory.store_scalar<uint32_t>(address,uint32_t(value)); break;
    default: memory.store_scalar<uint64_t>(address,value); break;
    }
}
static uint64_t old_load(GuestMemory& memory, uint32_t address, unsigned width) {
    switch (width) {
    case 1: return memory.load_scalar<uint8_t>(address);
    case 2: return memory.load_scalar<uint16_t>(address);
    case 4: return memory.load_scalar<uint32_t>(address);
    default: return memory.load_scalar<uint64_t>(address);
    }
}
#else
static void old_store(GuestMemory& memory, uint32_t address, uint64_t value, unsigned width) { reference_store(memory,address,value,width); }
static uint64_t old_load(GuestMemory& memory, uint32_t address, unsigned width) { return reference_load(memory,address,width); }
#endif
static void fast_store(GuestMemory& memory, uint32_t address, uint64_t value, unsigned width) {
    switch (width) {
    case 1: core::fast::store_u8(memory.base(),address,uint8_t(value)); break;
    case 2: core::fast::store_u16(memory.base(),address,uint16_t(value)); break;
    case 4: core::fast::store_u32(memory.base(),address,uint32_t(value)); break;
    default: core::fast::store_u64(memory.base(),address,value); break;
    }
}
static uint64_t fast_load(GuestMemory& memory, uint32_t address, unsigned width) {
    switch (width) {
    case 1: return core::fast::load_u8(memory.base(),address);
    case 2: return core::fast::load_u16(memory.base(),address);
    case 4: return core::fast::load_u32(memory.base(),address);
    default: return core::fast::load_u64(memory.base(),address);
    }
}
struct Vector16 { uint8_t u8[16]; };
#if CORE_FAST_GUEST_MEMORY
// SEH probes stay free of C++ objects (/EHsc); they report an access violation instead of a read.
static bool fast_load64_faults(const uint8_t* base, uint32_t address) {
    __try { (void)core::fast::load_u64(base,address); return false; }
    __except (GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) { return true; }
}
static bool fast_store32_faults(uint8_t* base, uint32_t address) {
    __try { core::fast::store_u32(base,address,0x11223344); return false; }
    __except (GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) { return true; }
}
#endif

static void test_fast_memory() {
    // Two address spaces run the same operations: old/reference path in one, fast path in the other.
    GuestMemory reference, fast;
    for (auto* memory:{&reference,&fast}) { memory->commit(0x1000,0x3000); memory->commit(0xfffff000,4096); }
    // Endianness: guest big-endian bytes in memory, host-order values in registers.
    fast_store(fast,0x1000,0x12345678,4);
    const uint8_t expected32[]={0x12,0x34,0x56,0x78};
    CHECK(std::memcmp(fast.base()+0x1000,expected32,4)==0 && fast_load(fast,0x1000,4)==0x12345678);
    fast_store(fast,0x1008,0x0123456789abcdefull,8);
    const uint8_t expected64[]={0x01,0x23,0x45,0x67,0x89,0xab,0xcd,0xef};
    CHECK(std::memcmp(fast.base()+0x1008,expected64,8)==0 && fast_load(fast,0x1008,8)==0x0123456789abcdefull);
    fast_store(fast,0x1010,0xbeef,2);
    CHECK(fast.base()[0x1010]==0xbe && fast.base()[0x1011]==0xef && fast_load(fast,0x1010,2)==0xbeef);
    // Aligned, unaligned, granule-crossing (128-byte reservation granule), page-crossing and top-of-space.
    const uint32_t edges[]={0x1000,0x1001,0x1003,0x1006,0x1079,0x107b,0x107d,0x107e,0x107f,0x1080,
        0x10ff,0x1ff9,0x1ffc,0x1fff,0x2000,0xfffffff8,0xfffffffc,0xfffffffe,0xffffffff};
    for (const uint32_t address:edges) for (const unsigned width:{1u,2u,4u,8u}) {
        if (uint64_t(address)+width>GuestMemory::size) continue;
        const uint64_t value=0xa1b2c3d4e5f60718ull>>(64-8*width);
        old_store(reference,address,value,width);
        fast_store(fast,address,value,width);
        CHECK(reference_load(fast,address,width)==value && fast_load(fast,address,width)==value);
        CHECK(old_load(fast,address,width)==value && fast_load(reference,address,width)==value);
    }
    // Randomized equivalence over mixed widths, values and addresses (including all granule edges).
    std::mt19937_64 random(20261030);
    for (unsigned i=0;i<200000;++i) {
        const unsigned width=1u<<(random()%4);
        const uint32_t address=0x1000+uint32_t(random()%(0x3000-width+1));
        const uint64_t value=random();
        if (random()%3) {
            old_store(reference,address,value,width);
            fast_store(fast,address,value,width);
        } else {
            CHECK(old_load(reference,address,width)==fast_load(fast,address,width));
        }
    }
    CHECK(std::memcmp(reference.base()+0x1000,fast.base()+0x1000,0x3000)==0);
    // stvx128: guest-order 16 bytes, written as one store; the old path is GuestMemory::write.
    Vector16 vector{};
    for (unsigned i=0;i<16;++i) vector.u8[i]=uint8_t(0x80+i*7);
    for (const uint32_t address:{0x1100u,0x1170u,0x1ff0u,0xfffffff0u,0x1101u,0x117du}) {
        reference.write(address,vector.u8,16);
        core::fast::store_vector(fast.base(),address,vector);
        CHECK(std::memcmp(fast.base()+address,vector.u8,16)==0);
    }
    // stvlx/stvrx: the old helpers store one byte at a time through core::store(...,1).
    for (unsigned misalign=0;misalign<16;++misalign) {
        const uint32_t address=0x2200+misalign*0x20;
        for (unsigned i=0;i<16-(address&15);++i) reference_store(reference,address+i,vector.u8[15-i],1);
        core::fast::store_vector_left(fast.base(),address,vector);
        const uint32_t right=0x2600+misalign*0x21;
        for (unsigned i=0;i<(right&15);++i) reference_store(reference,right-i-1,vector.u8[i],1);
        core::fast::store_vector_right(fast.base(),right,vector);
    }
    // dcbz/dcbz128 (32 and 128 bytes) and the defensive length check.
    for (auto* memory:{&reference,&fast}) std::memset(memory->base()+0x2800,0x5a,0x400);
    const uint8_t zeros[128]{};
    for (const auto& [address,length]:{std::pair{0x2800u,128u},std::pair{0x2900u,32u},std::pair{0x2a20u,32u},std::pair{0x2b03u,19u}}) {
        reference.write(address,zeros,length);
        core::fast::zero(fast.base(),address,length);
    }
    bool rejected=false;
    try { core::fast::zero(fast.base(),0x2800,129); } catch (const std::invalid_argument&) { rejected=true; }
    CHECK(rejected);
    CHECK(std::memcmp(reference.base()+0x1000,fast.base()+0x1000,0x3000)==0);
    CHECK(std::memcmp(reference.base()+0xfffff000,fast.base()+0xfffff000,4096)==0);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_RAW || CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
    // Reservation interplay: plain stores never touch stripe versions in these backends, so a
    // store_conditional after a plain store succeeds or fails exactly as after the old store.
    for (const unsigned width:{1u,2u,4u,8u}) for (const uint32_t offset:{0u,1u,4u,8u,0x7cu}) for (const bool same:{false,true}) {
        bool outcome[2];
        for (const bool use_fast:{false,true}) {
            auto& memory=use_fast ? fast : reference;
            reference_store(memory,0x1400,0x0102030405060708ull,8);
            reference_store(memory,0x1408,0x1112131415161718ull,8);
            reference_store(memory,0x1470,0x2122232425262728ull,8);
            reference_store(memory,0x1478,0x3132333435363738ull,8);
            ReservationTable::Token token;
            const auto reserved=memory.load_reserved(0x1400,8,token);
            const uint32_t address=0x1400+offset;
            const uint64_t value=same ? reference_load(memory,address,width) : ~reference_load(memory,address,width);
            if (use_fast) fast_store(memory,address,value,width); else old_store(memory,address,value,width);
            outcome[use_fast]=memory.store_conditional(0x1400,reserved+1,8,token);
            CHECK(!memory.store_conditional(0x1400,reserved+2,8,token));
        }
        CHECK(outcome[0]==outcome[1]);
        // Value-compare reservations: only a changed reserved doubleword breaks the reservation.
        CHECK(outcome[1]==(same || offset>=8));
    }
    CHECK(std::memcmp(reference.base()+0x1000,fast.base()+0x1000,0x3000)==0);
#endif
#if CORE_FAST_GUEST_MEMORY
    // The unchecked fast path relies on a reserved, never-committed guard after 4 GiB.
    MEMORY_BASIC_INFORMATION info{};
    CHECK(VirtualQuery(fast.base()+GuestMemory::size,&info,sizeof(info)));
    CHECK(info.State==MEM_RESERVE && info.AllocationBase==fast.base() && info.RegionSize>=GuestMemory::fast_guard_size);
    CHECK(fast_load64_faults(fast.base(),0xfffffffc) && fast_load64_faults(fast.base(),0xffffffff));
    CHECK(fast_store32_faults(fast.base(),0xfffffffe) && fast_store32_faults(fast.base(),0x60000000));
    CHECK(!fast_load64_faults(fast.base(),0xfffffff8));
    // An overrunning store faults before any byte is written (x86 checks the whole access).
    CHECK(fast.base()[0xfffffffe]==reference.base()[0xfffffffe] && fast.base()[0xffffffff]==reference.base()[0xffffffff]);
#endif
    std::cout << "fast guest memory equivalence checks passed\n";
}

int main() {
    test_fast_memory();
    GuestMemory memory;
    memory.commit(0x1000, 0x3000);
    memory.commit(0xfffff000, 4096);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    // The experiment disables page-version updates in every other backend.
    auto pages = memory.watch(0x1fff, 2);
    auto other = memory.watch(0x3000, 4096);
    auto empty = memory.watch(0xffffffff, 0);
#endif
    const uint16_t bytes = 0x1234;
    memory.write(0x1fff, &bytes, 2);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    CHECK(memory.written_since(pages));
    CHECK(!memory.written_since(other));
    CHECK(!memory.written_since(empty));
    CHECK(!memory.written_since(memory.capture_write_versions(0x1fff, 2)));
    auto last = memory.watch(0xffffffff, 1);
#endif
    memory.write(0xffffffff, &bytes, 1);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    CHECK(memory.written_since(last));
#endif
    bool rejected = false;
    try { memory.watch(0xffffffff, 2); } catch (const std::out_of_range&) { rejected = true; }
    CHECK(rejected);
    auto heap = memory.allocate_physical(8192, 65536);
    CHECK(heap >= 0xE0000000 && heap < 0xFFD00000 && heap % 65536 == 0);
    CHECK(memory.is_committed(heap,8192));
    CHECK(memory.protection(heap)==4 && memory.protection(0x60000000)==0);
    const auto cached=memory.allocate_physical(1,4096,0x404);
    CHECK(memory.protection(cached)==0x404 && memory.protection(cached+4095)==0x404);
    rejected=false;
    try { memory.allocate_physical(1,4096,0x40); } catch (const std::invalid_argument&) { rejected=true; }
    CHECK(rejected && !memory.is_committed(cached+4096,4096));
    CHECK(memory.physical_allocation_size(heap)==8192 && memory.physical_allocation_size(cached)==4096);
    for (const auto invalid:{0u,heap+1,heap+4096,0xffffffffu}) {
        CHECK(!memory.free_physical(invalid) && memory.physical_allocation_size(invalid)==0);
    }
    CHECK(memory.owns_physical(heap,8192) && !memory.owns_physical(heap,8193));
    for (bool pin_io:{false,true}) {
        auto pin=memory.pin_file_outputs(pin_io ? 0x1000 : heap+8191,1,pin_io ? heap+8190 : 0x2000);
        const auto before=memory.watch(heap,8192);
        rejected=false;
        try { memory.free_physical(heap); } catch (const std::runtime_error&) { rejected=true; }
        CHECK(rejected && memory.physical_allocation_size(heap)==8192 && memory.is_committed(heap,8192));
        CHECK(memory.owns_physical(heap,8192));
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
        CHECK(!memory.written_since(before)); // Only the reference backend updates page versions.
#endif
    }
    memory.write(heap,&bytes,2);
    const auto before_free=memory.watch(heap,8192);
    ReservationTable::Token physical_token;
    memory.load_reserved(heap,4,physical_token);
    const auto physical_bytes=memory.committed_bytes(0xE0000000,0x1FD00000);
    CHECK(memory.free_physical(heap));
    CHECK(!memory.owns_physical(heap,1) && memory.physical_allocation_size(heap)==0 && !memory.free_physical(heap));
    CHECK(!memory.is_committed(heap,8192) && memory.protection(heap)==0);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    CHECK(memory.written_since(before_free));
#endif
    CHECK(memory.committed_bytes(0xE0000000,0x1FD00000)==physical_bytes-8192);
    CHECK(memory.owns_physical(cached,4096));
    CHECK(memory.allocate_physical(4097,65536)==heap);
    uint16_t physical_reused=1; memory.read(heap,&physical_reused,2); CHECK(physical_reused==0);
#if CORE_MEMORY_BACKEND != CORE_MEMORY_BACKEND_RAW
    CHECK(!memory.store_conditional(heap,43,4,physical_token)); // raw compares values only
#endif
    CHECK(memory.free_physical(heap) && memory.free_physical(cached));
    // Repeated race resource churn must not exhaust the bounded physical arena.
    for (const auto protection:{4u,0x204u,0x404u}) for (unsigned i=0;i<260;++i) {
        const auto temporary=memory.allocate_physical(0x100001,65536,protection);
        CHECK(temporary==heap && memory.physical_allocation_size(temporary)==0x101000);
        CHECK(memory.protection(temporary)==protection && memory.free_physical(temporary));
        CHECK(!memory.is_committed(temporary,0x101000) && memory.protection(temporary)==0);
    }
    const auto first=memory.allocate_physical(4096),middle=memory.allocate_physical(4096),tail=memory.allocate_physical(4096);
    CHECK(memory.free_physical(middle));
    CHECK(memory.allocate_physical(1,16)==middle && memory.owns_physical(tail,4096));
    CHECK(memory.free_physical(first) && memory.free_physical(middle) && memory.free_physical(tail));
    CHECK(memory.allocate_physical(12288)==first);
    CHECK(memory.free_physical(first));
    rejected=false;
    try { memory.allocate_physical(1,0x40000000); } catch (const std::bad_alloc&) { rejected=true; }
    CHECK(rejected);
    CHECK(!memory.is_committed(0x60000000,4096));
    CHECK(!memory.is_committed(0xffffffff,2));
    CHECK(memory.allocate_virtual(1,false)==0x10000000);
    CHECK(memory.allocate_virtual(1,true)==0x40000000);
    const auto reserved=memory.allocate_virtual(65536,true,false);
    CHECK(!memory.is_committed(reserved,65536));
    CHECK(memory.protection(reserved)==4);
    CHECK(memory.commit_virtual(reserved,1));
    CHECK(memory.is_committed(reserved,65536));
    CHECK(!memory.commit_virtual(reserved+1,1));
    CHECK(!memory.commit_virtual(0x60000000,4096));
    memory.write(reserved,&bytes,2);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    const auto before_decommit=memory.watch(reserved,65536);
#endif
    ReservationTable::Token decommit_token;
    memory.load_reserved(reserved,4,decommit_token);
    CHECK(!memory.decommit_virtual(reserved+1,65536));
    CHECK(!memory.decommit_virtual(reserved,131072));
    CHECK(memory.decommit_virtual(reserved,65536));
    CHECK(memory.decommit_virtual(reserved,65536));
    CHECK(!memory.is_committed(reserved,65536) && memory.protection(reserved)==4);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    CHECK(memory.written_since(before_decommit));
#endif
    CHECK(memory.commit_virtual(reserved,65536));
    uint32_t recommitted=1; memory.read(reserved,&recommitted,4); CHECK(recommitted==0);
    CHECK(!memory.store_conditional(reserved,43,4,decommit_token));
    CHECK(memory.virtual_region_size(reserved)==65536 && memory.virtual_region_size(reserved+1)==0);
    CHECK(!memory.decommit_virtual(reserved,4096,true));
    const auto reserved_bytes=memory.reserved_virtual_bytes();
    CHECK(memory.decommit_virtual(reserved,65536,true));
    CHECK(memory.virtual_region_size(reserved)==0 && memory.reserved_virtual_bytes()==reserved_bytes-65536);
    CHECK(memory.protection(reserved)==0 && !memory.is_committed(reserved,65536));
    CHECK(!memory.commit_virtual(reserved,65536) && !memory.decommit_virtual(reserved,65536,true));
    const auto pending=memory.allocate_virtual(65536,true);
    for (bool pin_io:{false,true}) {
        auto pin=memory.pin_file_outputs(pin_io ? 0x1000 : pending,4,pin_io ? pending : 0x2000);
        rejected=false;
        try { memory.decommit_virtual(pending,65536); } catch (const std::runtime_error&) { rejected=true; }
        CHECK(rejected && memory.is_committed(pending,65536));
    }
    CHECK(memory.decommit_virtual(pending,65536,true));
    const auto gap=memory.allocate_virtual(65536,true);
    CHECK(gap==reserved);
    const auto adjacent=memory.allocate_virtual(65536,true);
    CHECK(adjacent==gap+65536);
    const auto guard=memory.allocate_virtual(65536,true);
    ReservationTable::Token stale;
    memory.load_reserved(gap,4,stale);
    memory.write(adjacent,&bytes,2);
    CHECK(memory.decommit_virtual(gap,65536,true) && memory.decommit_virtual(adjacent,65536,true));
    CHECK(memory.allocate_virtual(131072,true)==gap);
    uint16_t reused=1; memory.read(adjacent,&reused,2); CHECK(reused==0);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_RAW
    // Value reservations cannot detect a mapping reused with the same bytes.
    CHECK(memory.store_conditional(gap,1,4,stale) && memory.protection(gap)==4);
#else
    CHECK(!memory.store_conditional(gap,1,4,stale) && memory.protection(gap)==4);
#endif
    for (unsigned i=0;i<260;++i) {
        const auto temporary=memory.allocate_virtual(0x100030,true);
        CHECK(temporary==guard+65536 && memory.decommit_virtual(temporary,0x110000,true));
    }
    rejected=false;
    try { memory.allocate_virtual(0x10000001,true); } catch (const std::bad_alloc&) { rejected=true; }
    CHECK(rejected);
    ReservationTable::Token token;
    memory.load_reserved(0x1000, 4, token);
    CHECK(memory.store_conditional(0x1000, 42, 4, token));
    CHECK(!memory.store_conditional(0x1000, 43, 4, token));
    CHECK(memory.load_reserved(0x1000, 4, token) == 42);
    memory.write(0x1004, &bytes, 2);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_RAW || CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
    // Raw ordinary writes do not advance reservation counts.
    CHECK(memory.store_conditional(0x1000,43,4,token));
#else
    CHECK(!memory.store_conditional(0x1000, 43, 4, token));
#endif
    memory.load_reserved(0x1000, 4, token);
    std::thread writer([&] { memory.write(0x1000, &bytes, 2); });
    writer.join();
    CHECK(!memory.store_conditional(0x1000, 43, 4, token));
    memory.load_reserved(0x1000, 4, token);
    CHECK(!memory.store_conditional(0x1000, 43, 8, token));
    CHECK(!memory.store_conditional(0x1000,43,4,token));
    memory.load_reserved(0x1000,4,token);
    CHECK(!memory.store_conditional(0x1008,43,4,token));
    CHECK(!memory.store_conditional(0x1000,43,4,token));
    for (const unsigned width:{4u,8u}) {
        memory.load_reserved(0x1100,width,token);
        CHECK(memory.store_conditional(0x1100,17,width,token));
        uint8_t actual[8]; memory.read(0x1100,actual,width);
        for (unsigned i=0;i<width;++i) CHECK(actual[i]==(i==width-1 ? 17 : 0));
        CHECK(memory.load_reserved(0x1100,width,token)==17);
        std::thread aba_writer([&] {
            ReservationTable::Token writer_token;
            memory.load_reserved(0x1100,width,writer_token);
            CHECK(memory.store_conditional(0x1100,18,width,writer_token));
            memory.load_reserved(0x1100,width,writer_token);
            CHECK(memory.store_conditional(0x1100,17,width,writer_token));
        });
        aba_writer.join();
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_RAW
        CHECK(memory.store_conditional(0x1100,19,width,token));
#else
        CHECK(!memory.store_conditional(0x1100,19,width,token));
#endif
        CHECK(!memory.store_conditional(0x1100,20,width,token));
        // Restoring identical bytes after free defeats raw's value-only reservation.
        for (const bool physical:{false,true}) {
            const auto address=physical ? memory.allocate_physical(4096) : memory.allocate_virtual(4096,false);
            memory.load_reserved(address,width,token);
            CHECK(memory.store_conditional(address,17,width,token));
            CHECK(memory.load_reserved(address,width,token)==17);
            CHECK(physical ? memory.free_physical(address) : memory.decommit_virtual(address,4096,true));
            CHECK((physical ? memory.allocate_physical(4096) : memory.allocate_virtual(4096,false))==address);
            uint8_t restored[8]{};
            restored[width-1]=17;
            memory.write(address,restored,width);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_RAW
            CHECK(memory.store_conditional(address,19,width,token));
#else
            CHECK(!memory.store_conditional(address,19,width,token));
#endif
            CHECK(!memory.store_conditional(address,20,width,token));
            CHECK(physical ? memory.free_physical(address) : memory.decommit_virtual(address,4096,true));
        }
    }
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
    // A successful same-value store on a colliding stripe still invalidates the token.
    constexpr uint32_t alias=0x1100+1024*ReservationTable::granule;
    memory.commit(alias,8);
    memory.load_reserved(0x1100,8,token);
    ReservationTable::Token alias_token;
    const auto alias_value=memory.load_reserved(alias,8,alias_token);
    CHECK(memory.store_conditional(alias,alias_value,8,alias_token));
    CHECK(!memory.store_conditional(0x1100,21,8,token));
    CHECK(!memory.store_conditional(0x1100,22,8,token));
    ReservationTable table;
    static_assert(ReservationTable::stripe_count==1024);
    CHECK(&table.stripe(0)==&table.stripe(1024*ReservationTable::granule));
    auto& stripe=table.stripe(0);
    stripe.version=UINT64_MAX-1;
    CHECK(stripe.next_version()==UINT64_MAX);
    stripe.version=UINT64_MAX;
    rejected=false;
    try { stripe.next_version(); } catch (const std::overflow_error&) { rejected=true; }
    CHECK(rejected && stripe.version==UINT64_MAX);
#endif
    std::barrier rendezvous(2);
    GuestThread one(memory,[&] { CHECK(guest_thread && guest_thread->memory==&memory); guest_thread->pc=1; rendezvous.arrive_and_wait(); });
    GuestThread two(memory,[&] { CHECK(guest_thread && guest_thread->memory==&memory); guest_thread->pc=2; rendezvous.arrive_and_wait(); });
    one.join(); two.join();
    CHECK(one.state().pc==1 && two.state().pc==2 && guest_thread==nullptr);
    std::cout << "memory / write versions / reservation checks passed\n";
}
