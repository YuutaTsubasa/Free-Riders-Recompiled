#include "runtime.h"
#include "local_profile.h"
#include <Windows.h>
#include <stdexcept>
#include <iostream>
#include <bit>
#include <cmath>
#include <limits>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
namespace core::mydata_ach {
bool available() { return false; }
bool open_menu() { return false; }
}
void test_guest_device(GuestMemory&);
void test_guest_files(GuestMemory&);
void test_frame_clock(GuestMemory&);
void test_guest_services(GuestMemory&);
void test_guest_threads(GuestMemory&);
void test_guest_audio(GuestMemory&);
void test_profile_imports(GuestMemory&);
PPC_EXTERN_FUNC(guest_code_memory_probe);
#if CORE_FAST_GUEST_MEMORY
static bool fast_access_faults(uint8_t* base, uint32_t address) {
    __try { PPC_STORE_U64(address,0); return false; }
    __except (GetExceptionCode()==EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) { return true; }
}
#endif
// guest_code_memory_probe is compiled as generated guest code (CORE_GUEST_CODE): with
// CORE_FAST_MEMORY its core::store_vector/_left/_right/store_single/zero calls are the inline fast
// helpers. The expected bytes come from the out-of-line host helpers, which never changed.
static void test_guest_code_memory(GuestMemory& memory) {
    uint8_t* const base=memory.base();
    PPCContext ctx{};
    ctx.r3.u64=0x5800; // probe output block, 0x400 bytes
    for (unsigned i=0;i<16;++i) ctx.v1.u8[i]=uint8_t(0x40+i);
    ctx.f1.f64=-1.5; ctx.f2.u64=0x37F0000000000000ull; // normal and single-denormal stfs sources
    ctx.r4.u64=0x0123456789abcdefull;
    std::memset(base+0x5800,0xa5,0x400); std::memset(base+0x5c00,0xa5,0x400);
    guest_code_memory_probe(ctx,base);
    // The same operations through the out-of-line host helpers, 0x400 bytes higher.
    const uint32_t r=0x5c00;
    core::store(r+0x00,ctx.r4.u64,8); core::store(r+0x09,ctx.r4.u64,8); core::store(r+0x7e,ctx.r4.u32,4);
    core::store(r+0x13,ctx.r4.u16,2); core::store(r+0x16,ctx.r4.u8,1);
    core::store_vector(r+0x20,simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)ctx.v1.u8),
        simde_mm_load_si128((simde__m128i*)VectorMaskL)));
    core::store_vector_left(r+0x35,ctx.v1); core::store_vector_right(r+0x4b,ctx.v1);
    core::store_single(r+0x60,ctx.f1.u64); core::store_single(r+0x64,ctx.f2.u64);
    core::zero(r+0x100,128); core::zero(r+0x1a0,32);
    CHECK(std::memcmp(base+0x5800,base+0x5c00,0x400)==0);
    CHECK(ctx.r5.u64==ctx.r4.u64 && ctx.r6.u64==ctx.r4.u64 && ctx.r7.u32==ctx.r4.u32 && ctx.r8.u16==ctx.r4.u16 && ctx.r9.u8==ctx.r4.u8);
    CHECK(core::load(0x5860,4)==0xbfc00000);
    std::memset(base+0x5800,0,0x800);
}
static void test_a9_vectors() {
    PPCVRegister a{.f32={-1.0f,1.75f,2147483648.0f,std::numeric_limits<float>::infinity()}};
    auto result=core::convert_unsigned_words(a,0);
    const uint32_t expected_conversion[]={0,1,0x80000000,UINT32_MAX};
    CHECK(std::memcmp(result.u32,expected_conversion,16)==0);
    a=PPCVRegister{.f32={std::numeric_limits<float>::quiet_NaN(),-std::numeric_limits<float>::infinity(),
                        std::numeric_limits<float>::denorm_min(),1.5f}};
    a=core::convert_unsigned_words(a,31);
    const uint32_t expected_scaled[]={0,0,0,0xc0000000};
    CHECK(std::memcmp(a.u32,expected_scaled,16)==0);
    a=PPCVRegister{.f32={-0.0f,0.75f,4294967040.0f,4294967296.0f}};
    a=core::convert_unsigned_words(a,0);
    const uint32_t expected_boundary[]={0,0,0xffffff00,UINT32_MAX};
    CHECK(std::memcmp(a.u32,expected_boundary,16)==0);

    a=PPCVRegister{.s32={INT32_MIN,INT32_MAX,-10,100}};
    PPCVRegister b{.s32={-1,1,3,-101}};
    a=core::add_signed_words(a,b);
    const int32_t expected_sum[]={INT32_MIN,INT32_MAX,-7,-1};
    CHECK(std::memcmp(a.s32,expected_sum,16)==0);

    a=PPCVRegister{.u32={0x12345678,0x80000000,UINT32_MAX,65536}};
    b=PPCVRegister{.u32={0,65535,65536,0x80001234}};
    result=core::pack_modulo_words(a,b);
    const uint16_t expected_modulo[]={0,65535,0,0x1234,0x5678,0,65535,0};
    CHECK(std::memcmp(result.u16,expected_modulo,16)==0);
    b=core::pack_modulo_words(a,b);
    CHECK(std::memcmp(b.u16,expected_modulo,16)==0);

    for (unsigned i=0;i<16;++i) a.u8[i]=uint8_t(i+1);
    b=PPCVRegister{.u8={0x98}}; // Only count bits 3..6: three bytes.
    b=core::shift_left_octets(a,b);
    const uint8_t expected_octets[]={0,0,0,1,2,3,4,5,6,7,8,9,10,11,12,13};
    CHECK(std::memcmp(b.u8,expected_octets,16)==0);
    result=core::shift_left_octets(a,PPCVRegister{.u8={7}});
    CHECK(std::memcmp(result.u8,a.u8,16)==0);
    result=core::shift_left_octets(a,PPCVRegister{.u8={0xff}});
    CHECK(result.u64[0]==0 && result.u64[1]==0x0100000000000000ull);
    a=core::shift_left_octets(a,a); // Count zero, even when all operands alias.
    CHECK(a.u8[0]==1 && a.u8[15]==16);

    a=PPCVRegister{.u64={0xaaaaaaaaaaaaaaaaull,0x0123456789abcdefull}};
    b=PPCVRegister{.u64={0x5555555555555555ull,0xfedcba9876543210ull}};
    PPCVRegister mask{.u64={0x0f0f0f0f0f0f0f0full,UINT64_MAX}};
    mask=core::select_vector(a,b,mask);
    CHECK(mask.u64[0]==0xa5a5a5a5a5a5a5a5ull && mask.u64[1]==b.u64[1]);
    a=core::select_vector(a,b,PPCVRegister{});
    CHECK(a.u64[0]==0xaaaaaaaaaaaaaaaaull && a.u64[1]==0x0123456789abcdefull);
    b=core::select_vector(b,b,b);
    CHECK(b.u64[0]==0x5555555555555555ull && b.u64[1]==0xfedcba9876543210ull);

    a=PPCVRegister{.u16={0,1,254,255,256,32767,32768,65535}};
    b=PPCVRegister{.u16={65535,32768,257,256,255,254,1,0}};
    b=core::pack_unsigned_halfwords(a,b);
    const uint8_t expected_halfword_pack[]={255,255,255,255,255,254,1,0,0,1,254,255,255,255,255,255};
    CHECK(std::memcmp(b.u8,expected_halfword_pack,16)==0);

    a=PPCVRegister{.s8={-128,-1,127,-64,64,-2,1,0,-128,-1,127,-64,64,-2,1,0}};
    b=PPCVRegister{.u8={1,7,7,2,2,8,255,0,9,15,15,10,10,16,7,128}};
    b=core::shift_right_bytes(a,b);
    const int8_t expected_bytes[]={-64,-1,0,-16,16,-2,0,0,-64,-1,0,-16,16,-2,0,0};
    CHECK(std::memcmp(b.s8,expected_bytes,16)==0);

    a=PPCVRegister{.u32={UINT32_MAX,0x80000000,0x7fffffff,0}};
    b=PPCVRegister{.u32={0,0x7fffffff,0x80000000,0}};
    b=core::compare_unsigned_words(a,b);
    const uint32_t expected_compare[]={UINT32_MAX,UINT32_MAX,0,0};
    CHECK(std::memcmp(b.u32,expected_compare,16)==0);
    result=core::compare_unsigned_words(a,a);
    CHECK(result.u64[0]==0 && result.u64[1]==0);

    a=PPCVRegister{.u32={0,65535,65536,UINT32_MAX}};
    b=PPCVRegister{.u32={1,65534,0x80000000,0x7fffffff}};
    a=core::pack_unsigned_words(a,b);
    const uint16_t expected_word_pack[]={1,65534,65535,65535,0,65535,65535,65535};
    CHECK(std::memcmp(a.u16,expected_word_pack,16)==0);

    for (unsigned i=0;i<16;++i) { a.u8[i]=uint8_t(i); b.u8[i]=uint8_t(16+i); }
    simde_mm_store_si128((simde__m128i*)a.u8,simde_mm_alignr_epi8(
        simde_mm_load_si128((const simde__m128i*)a.u8),simde_mm_load_si128((const simde__m128i*)b.u8),4));
    const uint8_t expected_alias_shift[]={20,21,22,23,24,25,26,27,28,29,30,31,0,1,2,3};
    CHECK(std::memcmp(a.u8,expected_alias_shift,16)==0);
}
int main() try {
    test_a9_vectors();
    GuestMemory memory;
    memory.commit(0x1000,0x3000);
    memory.commit(0x70000000,0x1000);
    memory.commit(0x5000,0x3000);
    core::initialize_functions();
    core::initialize_imports();
    if (core::local_profile().enabled) {
        GuestThread profile_thread(memory,[&] { test_profile_imports(memory); });
        profile_thread.join(); std::cout<<"offline profile import integration passed\n"; return 0;
    }
    GuestThread thread(memory,[&] {
        // PPC_LOAD/STORE_* read the PPC_FUNC parameter `base` when CORE_FAST_MEMORY is on.
        [[maybe_unused]] uint8_t* const base=memory.base();
        PPCContext ctx{};
        core::initialize_context(ctx);
        __imp__EtxProducerRegister(ctx,memory.base()); CHECK(ctx.r3.u32==0xc0000002);
        CHECK((ctx.fpscr.getcsr()&0x1F80)==0x1F80);
        guest_thread->thread_object=0x70001000;
        guest_thread->tls_bank=0x3000;
        core::store(0x70000100,0x70001000,4);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
        // Only the reference backend updates page versions.
        auto snapshot=memory.watch(0x1000,4096);
#endif
        PPC_STORE_U32(0x1000,0x12345678);
        CHECK(PPC_LOAD_U32(0x1000)==0x12345678);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
        CHECK(memory.written_since(snapshot));
#endif
        const uint64_t scalar_value=0x123456789abcdef0ull;
        const uint8_t scalar_bytes[]={0x12,0x34,0x56,0x78,0x9a,0xbc,0xde,0xf0};
        for (const uint32_t address:{0x1200u,0x1201u,0x127du,0x1ffdu}) {
            // Aligned, unaligned, granule-crossing and page-crossing macro paths.
            PPC_STORE_U64(address,scalar_value); CHECK(PPC_LOAD_U64(address)==scalar_value);
            uint8_t actual[8]; memory.read(address,actual,8);
            CHECK(std::memcmp(actual,scalar_bytes,8)==0);
            PPC_STORE_U32(address,0x12345678); CHECK(PPC_LOAD_U32(address)==0x12345678);
            memory.read(address,actual,4); CHECK(std::memcmp(actual,scalar_bytes,4)==0);
            PPC_STORE_U16(address,0x1234); CHECK(PPC_LOAD_U16(address)==0x1234);
            memory.read(address,actual,2); CHECK(std::memcmp(actual,scalar_bytes,2)==0);
            PPC_STORE_U8(address,0x12); CHECK(PPC_LOAD_U8(address)==0x12);
        }
#if CORE_FAST_GUEST_MEMORY
        // Unchecked fast path: wrapping accesses run into the reserved guard and fault (memory_test).
        CHECK(fast_access_faults(base,0xfffffffcu));
#else
        bool scalar_rejected=false;
        try { PPC_STORE_U64(0xfffffffcu,0); } catch (const std::out_of_range&) { scalar_rejected=true; }
        CHECK(scalar_rejected);
        scalar_rejected=false;
        try { (void)PPC_LOAD_U32(0xfffffffeu); } catch (const std::out_of_range&) { scalar_rejected=true; }
        CHECK(scalar_rejected);
#endif
        for (const unsigned width:{1u,2u,4u,8u}) {
            CHECK(core::load_reserved(0x1000,4)==0x12345678);
            switch (width) {
            case 1: PPC_STORE_U8(0x1041,1); break;
            case 2: PPC_STORE_U16(0x1041,1); break;
            case 4: PPC_STORE_U32(0x1041,1); break;
            case 8: PPC_STORE_U64(0x1041,1); break;
            }
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_RAW || CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
            CHECK(core::store_conditional(0x1000,0x12345678,4));
#else
            CHECK(!core::store_conditional(0x1000,0x12345678,4));
#endif
        }
        PPCVRegister vector{};
        for (unsigned i=0;i<16;++i) vector.u8[i]=uint8_t(i);
        const auto original=vector;
        core::spill_vector(0x1010,vector,false);
        vector={};
        core::spill_vector(0x1010,vector,true);
        CHECK(std::memcmp(&original,&vector,16)==0);
        CHECK(PPC_LOAD_U8(0x1010)==15);
        PPCVRegister shift_input{.u16={0x8000,0xffff,0x1234,0x8001,1,0x8000,0x7fff,0x4321}};
        PPCVRegister shift_count{.u16={1,4,16,31,0,15,0xffff,17}};
        const auto left=core::shift_halfwords<false>(shift_input,shift_count);
        const auto right=core::shift_halfwords<true>(shift_input,shift_count);
        const uint16_t expected_left[]={0,0xfff0,0x1234,0x8000,1,0,0x8000,0x8642};
        const int16_t expected_right[]={-16384,-1,0x1234,-1,1,-1,0,0x2190};
        CHECK(std::memcmp(left.u16,expected_left,16)==0);
        CHECK(std::memcmp(right.s16,expected_right,16)==0);
        shift_count=core::shift_halfwords<true>(shift_input,shift_count);
        CHECK(std::memcmp(shift_count.s16,expected_right,16)==0);
        const auto logical_right=core::shift_right_halfwords(shift_input,PPCVRegister{.u16={1,4,16,31,0,15,0xffff,17}});
        const uint16_t expected_logical_right[]={0x4000,0x0fff,0x1234,1,1,1,0,0x2190};
        CHECK(std::memcmp(logical_right.u16,expected_logical_right,16)==0);
        const auto rotated=core::rotate_halfwords(shift_input,PPCVRegister{.u16={1,4,16,31,0,15,0xffff,17}});
        const uint16_t expected_rotate[]={1,0xffff,0x1234,0xc000,1,0x4000,0xbfff,0x8642};
        CHECK(std::memcmp(rotated.u16,expected_rotate,16)==0);
        shift_input=core::rotate_halfwords(shift_input,shift_input);
        const uint16_t expected_self_rotate[]={0x8000,0xffff,0x2341,3,2,0x8000,0xbfff,0x8642};
        CHECK(std::memcmp(shift_input.u16,expected_self_rotate,16)==0);
        PPCVRegister pack_a{.s32={INT32_MIN,-32769,32768,INT32_MAX}};
        PPCVRegister pack_b{.s32={-32768,-7,11,32767}};
        simde_mm_store_si128((simde__m128i*)pack_a.u8,simde_mm_packs_epi32(
            simde_mm_load_si128((const simde__m128i*)pack_b.u8),simde_mm_load_si128((const simde__m128i*)pack_a.u8)));
        const int16_t expected_pack[]={-32768,-7,11,32767,-32768,-32768,32767,32767};
        CHECK(std::memcmp(pack_a.s16,expected_pack,16)==0);
        pack_a=PPCVRegister{.s16={-129,-128,-1,0,1,126,127,128}};
        pack_b=PPCVRegister{.s16={INT16_MIN,INT16_MAX,30,-30,3,-3,100,-100}};
        simde_mm_store_si128((simde__m128i*)pack_a.u8,simde_mm_packs_epi16(
            simde_mm_load_si128((const simde__m128i*)pack_b.u8),simde_mm_load_si128((const simde__m128i*)pack_a.u8)));
        const int8_t expected_bytes[]={-128,127,30,-30,3,-3,100,-100,-128,-128,-1,0,1,126,127,127};
        CHECK(std::memcmp(pack_a.s8,expected_bytes,16)==0);
        pack_a=PPCVRegister{.u16={0,1,65535,65535,0x8000,100,200,300}};
        pack_b=PPCVRegister{.u16={1,2,65535,0,0x8001,101,202,304}};
        simde_mm_store_si128((simde__m128i*)pack_a.u8,simde_mm_avg_epu16(
            simde_mm_load_si128((const simde__m128i*)pack_a.u8),simde_mm_load_si128((const simde__m128i*)pack_b.u8)));
        const uint16_t expected_average[]={1,2,65535,32768,32769,101,201,302};
        CHECK(std::memcmp(pack_a.u16,expected_average,16)==0);
        PPCRegister number{}; number.u64=0x123456789ABCDEF0;
        core::spill_fpr(0x1020,number,false); number={}; core::spill_fpr(0x1020,number,true);
        CHECK(number.u64==0x123456789ABCDEF0);
        CHECK(core::load_reserved(0x1000,4)==0x12345678);
        CHECK(core::store_conditional(0x1000,7,4));
        CHECK(PPC_LOAD_U32(0x1000)==7);
        ctx.r3.u64=0x2000;
        __imp__RtlInitializeCriticalSection(ctx,memory.base());
        CHECK(PPC_LOAD_U32(0x2010)==0xffffffff);
        core::store(0x2100,1,1); core::store(0x2110,0xffffffff,4);
        ctx.r3.u64=0x2100;
        __imp__RtlEnterCriticalSection(ctx,memory.base());
        __imp__RtlLeaveCriticalSection(ctx,memory.base());
        ctx.r3.u64=0x2000;
        __imp__RtlEnterCriticalSection(ctx,memory.base());
        __imp__RtlEnterCriticalSection(ctx,memory.base());
        CHECK(PPC_LOAD_U32(0x2014)==2);
        bool locked_reinitialize=false;
        try { __imp__RtlInitializeCriticalSection(ctx,memory.base()); }
        catch (const std::runtime_error&) { locked_reinitialize=true; }
        CHECK(locked_reinitialize && PPC_LOAD_U32(0x2014)==2);
        __imp__RtlLeaveCriticalSection(ctx,memory.base());
        __imp__RtlLeaveCriticalSection(ctx,memory.base());
        CHECK(PPC_LOAD_U32(0x2010)==0xffffffff);
        __imp__RtlInitializeCriticalSection(ctx,memory.base());
        CHECK(PPC_LOAD_U32(0x2010)==0xffffffff && PPC_LOAD_U32(0x2014)==0);
        __imp__RtlEnterCriticalSection(ctx,memory.base());
        __imp__RtlLeaveCriticalSection(ctx,memory.base());
        __imp__KeGetCurrentProcessType(ctx,memory.base());
        CHECK(ctx.r3.u64==1);
        __imp__KeTlsAlloc(ctx,memory.base());
        const auto tls_slot=ctx.r3.u32;
        CHECK(tls_slot<64);
        ctx.r4.u64=0x12345678;
        __imp__KeTlsSetValue(ctx,memory.base()); CHECK(ctx.r3.u64==1);
        ctx.r3.u64=tls_slot; __imp__KeTlsGetValue(ctx,memory.base()); CHECK(ctx.r3.u64==0x12345678);
        __imp__KeQueryPerformanceFrequency(ctx,memory.base()); CHECK(ctx.r3.u64==49875000);
        auto before=core::time_base(); CHECK(core::time_base()>=before);
        ctx.r3.u64=0x1330; __imp__KeQuerySystemTime(ctx,memory.base());
        const auto system_before=core::load(0x1330,8);
        ctx.r3.u64=0x1330; __imp__KeQuerySystemTime(ctx,memory.base());
        CHECK(system_before>0 && core::load(0x1330,8)>=system_before);
        ctx.r1.u64=0x7000;
        ctx.r3.u64=0x2000; __imp__RtlEnterCriticalSection(ctx,memory.base());
        core::store(0x5060,1,4); core::store(0x1A80,0x2000,4);
        ctx.r12.u64=0x5140; ctx.r21.u64=0x1500; ctx.lr=0x12345678;
        sub_824E2A40(ctx,memory.base());
        CHECK(ctx.r1.u64==0x7000 && ctx.lr==0x12345678 && core::load(0x6FF0,8)==0x1500);
        CHECK(core::load(0x2014,4)==0);
        core::store(0x1030,0,4); core::store(0x1034,4097,4);
        ctx.r3.u64=0x1030; ctx.r4.u64=0x1034; ctx.r5.u64=0x3000; ctx.r6.u64=4; ctx.r7.u64=0;
        __imp__NtAllocateVirtualMemory(ctx,memory.base());
        CHECK(ctx.r3.u64==0 && core::load(0x1030,4)==0x10000000 && core::load(0x1034,4)==8192);
        ctx.r3.u64=0xffffffff; ctx.r4.u64=0x1034;
        __imp__NtAllocateVirtualMemory(ctx,memory.base());
        CHECK(ctx.r3.u64==0xC000000D);
        core::store(0x1030,0,4); core::store(0x1034,1048576,4);
        ctx.r3.u64=0x1030; ctx.r4.u64=0x1034; ctx.r5.u64=0x60002000;
        __imp__NtAllocateVirtualMemory(ctx,memory.base());
        CHECK(ctx.r3.u64==0 && core::load(0x1030,4)==0x40000000 && !memory.is_committed(0x40000000,4096));
        ctx.r3.u64=0x1030; ctx.r5.u64=0x60001000;
        __imp__NtAllocateVirtualMemory(ctx,memory.base());
        CHECK(ctx.r3.u64==0 && memory.is_committed(0x40000000,1048576));
        const auto virtual_reserved=memory.reserved_virtual_bytes();
        core::store(0x40000000,0x40000000,4);
        core::store(0x1034,1,4);
        ctx.r3.u64=0x40000000; ctx.r4.u64=0x1034; ctx.r5.u64=0x4000; ctx.r6.u64=0;
        __imp__NtFreeVirtualMemory(ctx,memory.base());
        CHECK(ctx.r3.u32==0xC000000D && memory.is_committed(0x40000000,65536));
        core::store(0x1030,0x40000000,4);
        ctx.r3.u64=0x1030;
        __imp__NtFreeVirtualMemory(ctx,memory.base());
        CHECK(ctx.r3.u32==0 && core::load(0x1034,4)==65536 && !memory.is_committed(0x40000000,65536));
        CHECK(memory.protection(0x40000000)==4 && memory.reserved_virtual_bytes()==virtual_reserved);
        ctx.r3.u64=0x40000000; __imp__MmQueryAddressProtect(ctx,memory.base()); CHECK(ctx.r3.u32==4);
        ctx.r3.u64=0x1030; ctx.r5.u64=0x60001000; ctx.r6.u64=4;
        __imp__NtAllocateVirtualMemory(ctx,memory.base());
        CHECK(ctx.r3.u32==0 && core::load(0x40000000,4)==0);
        core::store(0x1034,0,4);
        ctx.r3.u64=0x1030; ctx.r5.u64=0x8000; ctx.r6.u64=0;
        __imp__NtFreeVirtualMemory(ctx,memory.base());
        CHECK(ctx.r3.u32==0 && core::load(0x1030,4)==0x40000000 && core::load(0x1034,4)==1048576);
        CHECK(memory.protection(0x40000000)==0 && memory.reserved_virtual_bytes()==virtual_reserved-1048576);
        ctx.r3.u64=0x40000000; __imp__MmQueryAddressProtect(ctx,memory.base()); CHECK(ctx.r3.u32==0);
        core::store(0x1034,0,4); ctx.r3.u64=0x1030;
        __imp__NtFreeVirtualMemory(ctx,memory.base()); CHECK(ctx.r3.u32==0xC0000001);
        ctx.r3.u64=0; ctx.r4.u64=4097; ctx.r5.u64=4; ctx.r6.u64=0; ctx.r7.u64=0xffffffff; ctx.r8.u64=65536;
        __imp__MmAllocatePhysicalMemoryEx(ctx,memory.base());
        CHECK(ctx.r3.u64==0xE0000000 && memory.is_committed(ctx.r3.u32,4097));
        const auto physical=ctx.r3.u32;
        ctx.r4.u64=0x12345678; ctx.r5.u64=0x87654321;
        __imp__MmQueryAllocationSize(ctx,memory.base());
        CHECK(ctx.r3.u64==8192 && ctx.r4.u64==0x12345678 && ctx.r5.u64==0x87654321);
        ctx.r3.u64=physical+1; __imp__MmQueryAllocationSize(ctx,memory.base()); CHECK(ctx.r3.u64==0);
        ctx.r3.u64=0xabcdef; ctx.r4.u64=physical+1;
        bool invalid_physical_free=false;
        try { __imp__MmFreePhysicalMemory(ctx,memory.base()); }
        catch (const std::runtime_error&) { invalid_physical_free=true; }
        CHECK(invalid_physical_free && memory.owns_physical(physical,8192));
        ctx.r4.u64=physical; __imp__MmFreePhysicalMemory(ctx,memory.base());
        CHECK(ctx.r3.u64==0 && ctx.r4.u64==physical && ctx.r5.u64==0x87654321 && !memory.is_committed(physical,8192));
        ctx.r3.u64=physical; __imp__MmQueryAllocationSize(ctx,memory.base()); CHECK(ctx.r3.u64==0);
        invalid_physical_free=false;
        try { __imp__MmFreePhysicalMemory(ctx,memory.base()); }
        catch (const std::runtime_error&) { invalid_physical_free=true; }
        CHECK(invalid_physical_free);
        ctx.r3.u64=0; ctx.r4.u64=32; ctx.r5.u64=0x204;
        __imp__MmAllocatePhysicalMemoryEx(ctx,memory.base()); CHECK(ctx.r3.u32!=0 && memory.is_committed(ctx.r3.u32,32));
        __imp__MmQueryAddressProtect(ctx,memory.base()); CHECK(ctx.r3.u32==0x204);
        ctx.r3.u64=1;
        __imp__MmAllocatePhysicalMemoryEx(ctx,memory.base()); CHECK(ctx.r3.u64==0);
        ctx.r3.u64=0x1100; core::store(0x1100,104,4);
        __imp__MmQueryStatistics(ctx,memory.base());
        CHECK(ctx.r3.u32==0 && core::load(0x1100,4)==104 && core::load(0x1104,4)==0x20000);
        CHECK(core::load(0x110c,4)<core::load(0x1104,4) && core::load(0x1114,4)==memory.reserved_virtual_bytes());
        CHECK(core::load(0x110c,4)+memory.committed_bytes(0,GuestMemory::size)/4096==0x20000);
        core::store(0x1100,100,4); ctx.r3.u64=0x1100;
        __imp__MmQueryStatistics(ctx,memory.base()); CHECK(ctx.r3.u32==0xC0000023);
        ctx.r3.u64=0x1200; __imp__XGetVideoMode(ctx,memory.base());
        CHECK(core::load(0x1200,4)==1280 && core::load(0x1204,4)==720 && core::load(0x1214,4)==0x42700000);
        const char module[]="xam.xex"; memory.write(0x1400,module,sizeof(module));
        ctx.r3.u64=0x1400; ctx.r4.u64=9; ctx.r5.u64=0; ctx.r6.u64=0x1420;
        __imp__XexLoadImage(ctx,memory.base()); CHECK(ctx.r3.u32==0 && core::load(0x1420,4)==0x71500000);
        ctx.r3.u64=0x71500000; ctx.r4.u64=0xaff; ctx.r5.u64=0x1424;
        __imp__XexGetProcedureAddress(ctx,memory.base()); CHECK(ctx.r3.u32==0xc0000263 && core::load(0x1424,4)==0);
        __imp__RtlNtStatusToDosError(ctx,memory.base()); CHECK(ctx.r3.u32==127);
        ctx.r3.u64=0xc0000034; __imp__RtlNtStatusToDosError(ctx,memory.base()); CHECK(ctx.r3.u32==2);
        ctx.r3.u64=0xc0000011; __imp__RtlNtStatusToDosError(ctx,memory.base()); CHECK(ctx.r3.u32==38);
        ctx.r3.u64=0x71500000; __imp__XexUnloadImage(ctx,memory.base()); CHECK(ctx.r3.u32==0);
        ctx.r3.u64=0; ctx.r4.u64=0x1420; __imp__XexGetModuleHandle(ctx,memory.base());
        CHECK(ctx.r3.u32==0 && core::load(0x1420,4)==0x90001000);
        memory.commit(0x90010000,0x1000);
        core::store(0x90010000,0x58455832,4); core::store(0x90010014,1,4);
        core::store(0x90010018,0x2ff,4); core::store(0x9001001c,0x100,4);
        core::store(0x90010100,20,4); memory.write(0x90010104,"TEST\0\0\0\0",8);
        core::store(0x9001010c,0x1500,4); core::store(0x90010110,4,4);
        memory.write(0x1440,"TEST",5);
        ctx.r3.u64=0x90001000; ctx.r4.u64=0x1440; ctx.r5.u64=0x1420; ctx.r6.u64=0x1424;
        __imp__XexGetModuleSection(ctx,memory.base());
        CHECK(ctx.r3.u32==0 && core::load(0x1420,4)==0x1500 && core::load(0x1424,4)==4);
        uint64_t counter=0x100000001ull;
        CHECK(core::counter_zero_false(counter,false) && counter==0x100000000ull);
        CHECK(core::counter_nonzero_true(counter,true) && counter==0xffffffffull);
        uint8_t carry=1; CHECK(core::subfze(0,carry)==0 && carry==1);
        const struct { uint64_t left,right,result; uint8_t carry; } sums[]={
            {0,0,0,0},{0xffffffff,1,0x100000000,1},
            {0x100000000,0xffffffff,0x1ffffffff,0},{UINT64_MAX,1,0,1},
            {0x8000000000000000,0x8000000000000000,0,0},
            {0x80000000,0x80000000,0x100000000,1},{0xffffffff,0xffffffff,0x1fffffffe,1}
        };
        for (const auto& value:sums) {
            uint64_t destination=value.left; carry=2;
            core::addc(destination,destination,value.right,carry);
            CHECK(destination==value.result && carry==value.carry);
            destination=value.right; carry=2;
            core::addc(destination,value.left,destination,carry);
            CHECK(destination==value.result && carry==value.carry);
        }
        carry=0; CHECK(core::subfze(0,carry)==UINT64_MAX && carry==0);
        carry=1; CHECK(core::subfze(1,carry)==UINT64_MAX && carry==0);
        carry=1; CHECK(core::subfze(0x100000000ull,carry)==0xffffffff00000000ull && carry==1);
        carry=2; bool invalid_carry=false;
        try { core::subfze(0,carry); } catch (const std::runtime_error&) { invalid_carry=true; }
        CHECK(invalid_carry && carry==2);
        for (uint64_t source:{0ull,1ull,0xffffffffull,0x100000000ull,UINT64_MAX})
            for (uint8_t input:{uint8_t(0),uint8_t(1)}) {
                carry=input;
                CHECK(core::addme(source,carry)==source+uint64_t(input)-1);
                CHECK(carry==(uint64_t(uint32_t(source))+UINT32_MAX+input>UINT32_MAX));
            }
        carry=2; invalid_carry=false;
        try { core::addme(0,carry); } catch (const std::runtime_error&) { invalid_carry=true; }
        CHECK(invalid_carry && carry==2);
        const struct { uint64_t source; uint32_t expected; } singles[] = {
            {0x3FF0000018000000ull,0x3F800000}, {0x36A0000000000000ull,1},
            {0x7FF0000020000000ull,0x7F800001}, {0x8000000000000000ull,0x80000000}
        };
        CHECK(core::single_to_double_bits(1)==0x36a0000000000000ull);
        CHECK(core::single_to_double_bits(0x7f800001)==0x7ff0000020000000ull);
        CHECK(core::single_to_double_bits(0)==0 && core::single_to_double_bits(0x80000000)==0x8000000000000000ull);
        CHECK(core::single_to_double_bits(0x3f800000)==0x3ff0000000000000ull);
        for (const auto& value:singles) {
            core::store_single(0x1320,value.source); CHECK(core::load(0x1320,4)==value.expected);
        }
        bool invalid_single=false;
        try { core::store_single(0x1320,1); } catch (const std::runtime_error&) { invalid_single=true; }
        CHECK(invalid_single && core::load(0x1320,4)==0x80000000);
        PPCVRegister a{},b{};
        a.f32[0]=2; a.f32[1]=-2; a.f32[2]=0; a.f32[3]=std::numeric_limits<float>::quiet_NaN();
        for (auto& lane:b.f32) lane=1;
        auto bounds=core::compare_bounds(a,b);
        CHECK(bounds.u32[0]==0x80000000 && bounds.u32[1]==0x40000000 && bounds.u32[2]==0 && bounds.u32[3]==0xc0000000);
        a={}; a.u16[0]=0x3c00; a.u16[1]=0xc000; a.u16[2]=1; a.u16[3]=0x7c00;
        auto halves=core::unpack_half(a,4);
        CHECK(halves.f32[0]==1 && halves.f32[1]==-2 && halves.f32[2]==std::ldexp(1.0f,-24) && std::isinf(halves.f32[3]));
        halves=core::unpack_half(a,2); CHECK(halves.f32[3]==-2 && halves.f32[2]==1 && halves.f32[1]==0 && halves.f32[0]==1);
        for (unsigned i=0;i<16;++i) a.u8[i]=uint8_t(i);
        core::store_vector_left(0x1303,a); CHECK(core::load(0x1303,1)==15 && core::load(0x130f,1)==3);
        core::store_vector_right(0x1313,a); CHECK(core::load(0x1312,1)==0 && core::load(0x1310,1)==2);
        test_guest_code_memory(memory);
        bool rejected=false;
        try { core::call_indirect(ctx,memory.base(),0); } catch (const std::runtime_error&) { rejected=true; }
        CHECK(rejected);
        test_guest_device(memory);
        test_guest_files(memory);
        test_frame_clock(memory);
        ctx.r3.u64=0x82000000; __imp__MmQueryAddressProtect(ctx,memory.base()); CHECK(ctx.r3.u32==2);
        test_guest_services(memory);
        test_guest_threads(memory);
        test_guest_audio(memory);
    });
    thread.join();
    CHECK(core::report_guest_threads()==10);
    std::cout << "generated store ABI / spills / imports / indirect guard passed\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n'; return 1;
}
