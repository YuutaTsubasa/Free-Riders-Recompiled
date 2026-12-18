// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "guest_thread.h"
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstring>
#include <stdexcept>
#include "capture/observer.h"

struct PPCContext;
namespace core {
#if CORE_CAPTURE_MODE || CORE_LIVE_COMMANDS
capture::Call capture_enter(uint32_t pc,uint32_t lr,std::array<uint64_t,8> args);
void capture_leave(const capture::Call&,uint32_t result);
void capture_constants(uint32_t device);
void capture_resolve(std::array<uint32_t,8>,uint64_t depth,uint32_t stack);
#endif
void call_indirect(PPCContext&, uint8_t*, uint32_t);
[[noreturn]] void unsupported(uint32_t pc, const char* instruction);
uint64_t load(uint32_t address, unsigned width);
void store(uint32_t address, uint64_t value, unsigned width);
void zero(uint32_t address, unsigned length);
uint64_t load_reserved(uint32_t address, unsigned width);
bool store_conditional(uint32_t address, uint64_t value, unsigned width);
uint64_t time_base();
void import(PPCContext&, const char* module, uint32_t ordinal);
}
#if CORE_FAST_GUEST_MEMORY
// Generated code receives the flat guest base as the PPC_FUNC parameter `base`; every host entry
// passes GuestMemory::base() of the running thread's memory (main, guest_threads, guest_audio).
#include "guest_memory_fast.h"
#define PPC_LOAD_U8(a) core::fast::load_u8(base,uint32_t(a))
#define PPC_LOAD_U16(a) core::fast::load_u16(base,uint32_t(a))
#define PPC_LOAD_U32(a) core::fast::load_u32(base,uint32_t(a))
#define PPC_LOAD_U64(a) core::fast::load_u64(base,uint32_t(a))
#define PPC_STORE_U8(a,v) core::fast::store_u8(base,uint32_t(a),uint8_t(v))
#define PPC_STORE_U16(a,v) core::fast::store_u16(base,uint32_t(a),uint16_t(v))
#define PPC_STORE_U32(a,v) core::fast::store_u32(base,uint32_t(a),uint32_t(v))
#define PPC_STORE_U64(a,v) core::fast::store_u64(base,uint32_t(a),uint64_t(v))
#elif CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
#define PPC_LOAD_U8(a) uint8_t(core::load(uint32_t(a),1))
#define PPC_LOAD_U16(a) uint16_t(core::load(uint32_t(a),2))
#define PPC_LOAD_U32(a) uint32_t(core::load(uint32_t(a),4))
#define PPC_LOAD_U64(a) core::load(uint32_t(a),8)
#define PPC_STORE_U8(a,v) core::store(uint32_t(a),uint8_t(v),1)
#define PPC_STORE_U16(a,v) core::store(uint32_t(a),uint16_t(v),2)
#define PPC_STORE_U32(a,v) core::store(uint32_t(a),uint32_t(v),4)
#define PPC_STORE_U64(a,v) core::store(uint32_t(a),uint64_t(v),8)
#else
#define PPC_LOAD_U8(a) guest_thread->memory->load_scalar<uint8_t>(uint32_t(a))
#define PPC_LOAD_U16(a) guest_thread->memory->load_scalar<uint16_t>(uint32_t(a))
#define PPC_LOAD_U32(a) guest_thread->memory->load_scalar<uint32_t>(uint32_t(a))
#define PPC_LOAD_U64(a) guest_thread->memory->load_scalar<uint64_t>(uint32_t(a))
#define PPC_STORE_U8(a,v) guest_thread->memory->store_scalar<uint8_t>(uint32_t(a),uint8_t(v))
#define PPC_STORE_U16(a,v) guest_thread->memory->store_scalar<uint16_t>(uint32_t(a),uint16_t(v))
#define PPC_STORE_U32(a,v) guest_thread->memory->store_scalar<uint32_t>(uint32_t(a),uint32_t(v))
#define PPC_STORE_U64(a,v) guest_thread->memory->store_scalar<uint64_t>(uint32_t(a),uint64_t(v))
#endif
#define PPC_CALL_INDIRECT_FUNC(a) core::call_indirect(ctx,base,uint32_t(a))
#include "ppc_recomp_shared.h"
#ifdef CORE_FUNC_CENSUS
#include "func_census.h"
#undef PPC_FUNC_PROLOGUE
#define PPC_FUNC_PROLOGUE() do { \
    __builtin_assume(((size_t)base & 0x1F) == 0); \
    static const unsigned core_census_slot=core::census::register_function(__func__); \
    core::census::hit(core_census_slot); \
} while(0)
#endif
namespace core {
// Ported from upstream src/vector_integer.h (GPL-3.0): reversed host lanes;
// like the existing core/XenonRecomp operations, VSCR SAT is not modeled.
inline PPCVRegister convert_unsigned_words(const PPCVRegister& b, unsigned scale) {
    PPCVRegister result{};
    for (unsigned i=0;i<4;++i) {
        const double x=double(b.f32[i])*double(uint64_t{1}<<scale);
        result.u32[i]=!(x>0) ? 0u : x>=4294967296.0 ? UINT32_MAX : uint32_t(x);
    }
    return result;
}
inline PPCVRegister add_signed_words(const PPCVRegister& a, const PPCVRegister& b) {
    PPCVRegister result{};
    for (unsigned i=0;i<4;++i)
        result.s32[i]=int32_t(std::clamp<int64_t>(int64_t(a.s32[i])+b.s32[i],INT32_MIN,INT32_MAX));
    return result;
}
inline PPCVRegister pack_modulo_words(const PPCVRegister& a, const PPCVRegister& b) {
    PPCVRegister result{};
    for (unsigned i=0;i<4;++i) {
        result.u16[i]=uint16_t(b.u32[i]);
        result.u16[4+i]=uint16_t(a.u32[i]);
    }
    return result;
}
inline PPCVRegister shift_left_octets(const PPCVRegister& a, const PPCVRegister& b) {
    const unsigned shift=(b.u8[0]>>3)&15;
    PPCVRegister result{};
    for (unsigned i=shift;i<16;++i) result.u8[i]=a.u8[i-shift];
    return result;
}
inline PPCVRegister select_vector(const PPCVRegister& a, const PPCVRegister& b, const PPCVRegister& mask) {
    PPCVRegister result{};
    for (unsigned i=0;i<2;++i) result.u64[i]=(a.u64[i]&~mask.u64[i])|(b.u64[i]&mask.u64[i]);
    return result;
}
inline PPCVRegister pack_unsigned_halfwords(const PPCVRegister& a, const PPCVRegister& b) {
    PPCVRegister result{};
    for (unsigned i=0;i<8;++i) {
        result.u8[i]=uint8_t(std::min<uint16_t>(b.u16[i],255));
        result.u8[8+i]=uint8_t(std::min<uint16_t>(a.u16[i],255));
    }
    return result;
}
inline PPCVRegister shift_right_bytes(const PPCVRegister& a, const PPCVRegister& b) {
    PPCVRegister result{};
    for (unsigned i=0;i<16;++i) result.s8[i]=int8_t(a.s8[i]>>(b.u8[i]&7));
    return result;
}
inline PPCVRegister compare_unsigned_words(const PPCVRegister& a, const PPCVRegister& b) {
    PPCVRegister result{};
    for (unsigned i=0;i<4;++i) result.u32[i]=a.u32[i]>b.u32[i] ? UINT32_MAX : 0;
    return result;
}
inline PPCVRegister pack_unsigned_words(const PPCVRegister& a, const PPCVRegister& b) {
    PPCVRegister result{};
    for (unsigned i=0;i<4;++i) {
        result.u16[i]=uint16_t(std::min<uint32_t>(b.u32[i],65535));
        result.u16[4+i]=uint16_t(std::min<uint32_t>(a.u32[i],65535));
    }
    return result;
}
inline PPCVRegister shift_right_halfwords(const PPCVRegister& a, const PPCVRegister& b) {
    PPCVRegister result{};
    for (unsigned i=0;i<8;++i) result.u16[i]=a.u16[i]>>(b.u16[i]&15);
    return result;
}
inline PPCVRegister rotate_halfwords(const PPCVRegister& a, const PPCVRegister& b) {
    PPCVRegister result{};
    for (unsigned i=0;i<8;++i) result.u16[i]=std::rotl(a.u16[i],b.u16[i]&15);
    return result;
}
// Upstream vector_integer.h: per-lane counts use four bits; reversed host lanes pair unchanged.
template<bool arithmetic>
inline PPCVRegister shift_halfwords(const PPCVRegister& a, const PPCVRegister& b) {
    PPCVRegister result{};
    for (unsigned i=0;i<8;++i)
        result.u16[i]=arithmetic ? uint16_t(a.s16[i]>>(b.u16[i]&15)) : uint16_t(a.u16[i]<<(b.u16[i]&15));
    return result;
}
inline void store_vector(uint32_t address, simde__m128i value) {
    guest_thread->memory->write(address, &value, sizeof(value));
}
inline void spill_fpr(uint32_t address, PPCRegister& value, bool restore) {
    if (restore) value.u64 = load(address,8);
    else store(address,value.u64,8);
}
inline void spill_vector(uint32_t address, PPCVRegister& value, bool restore) {
    if (restore) {
        simde__m128i bytes;
        guest_thread->memory->read(address,&bytes,sizeof(bytes));
        simde_mm_store_si128(reinterpret_cast<simde__m128i*>(value.u8),
            simde_mm_shuffle_epi8(bytes,simde_mm_load_si128(reinterpret_cast<const simde__m128i*>(VectorMaskL))));
    } else store_vector(address,simde_mm_shuffle_epi8(simde_mm_load_si128(reinterpret_cast<const simde__m128i*>(value.u8)),
            simde_mm_load_si128(reinterpret_cast<const simde__m128i*>(VectorMaskL))));
}
inline bool counter_zero_false(uint64_t& counter, bool condition) {
    --counter;
    return uint32_t(counter)==0 && !condition;
}
inline bool counter_nonzero_true(uint64_t& counter, bool condition) {
    --counter;
    return uint32_t(counter)!=0 && condition;
}
inline uint64_t subfze(uint64_t source, uint8_t& carry) {
    if (carry>1) throw std::runtime_error("subfze requires a one-bit carry");
    const uint64_t result = ~source + carry;
    carry = carry && uint32_t(source) == 0;
    return result;
}
// Full GPR result with the console's 32-bit carry, from upstream integer_arithmetic.cpp (GPL-3.0).
inline void addc(uint64_t& destination, uint64_t left, uint64_t right, uint8_t& carry) {
    const uint64_t low_sum=uint64_t(uint32_t(left))+uint32_t(right);
    destination=left+right;
    carry=low_sum>UINT32_MAX;
}
inline uint64_t addme(uint64_t source, uint8_t& carry) {
    if (carry>1) throw std::runtime_error("addme requires a one-bit carry");
    const uint64_t result=source+uint64_t(carry)-1;
    carry=carry || uint32_t(source)!=0;
    return result;
}
// From upstream memory_update_forms.cpp (GPL-3.0): preserve lfs NaN payloads and subnormals.
inline uint64_t single_to_double_bits(uint32_t single) {
    const uint64_t sign=uint64_t(single>>31)<<63;
    const uint32_t exponent=(single>>23)&0xff;
    uint64_t fraction=single&0x7fffff;
    if (exponent==0xff) return sign|(uint64_t(0x7ff)<<52)|(fraction<<29);
    if (exponent) return sign|(uint64_t(exponent+1023-127)<<52)|(fraction<<29);
    if (!fraction) return sign;
    unsigned shift=0;
    while (!(fraction&0x800000)) { fraction<<=1; ++shift; }
    return sign|(uint64_t(1-127-int(shift)+1023)<<52)|((fraction&0x7fffff)<<29);
}
// Ported bit extraction preserves stfsu truncation and NaN payloads independently of host FP mode.
inline uint32_t single_bits(uint64_t source) {
    const uint32_t exponent=uint32_t((source>>52)&0x7FF);
    uint32_t bits;
    if (exponent>896 || (source&0x7FFFFFFFFFFFFFFFull)==0)
        bits=uint32_t((source>>32)&0xC0000000ull)|uint32_t((source>>29)&0x3FFFFFFFull);
    else {
        if (exponent<874) throw std::runtime_error("undefined nonzero stfsu source exponent");
        const uint64_t significand=(1ull<<52)|(source&0x000FFFFFFFFFFFFFull);
        bits=uint32_t((source>>32)&0x80000000ull)|uint32_t(significand>>(926-exponent));
    }
    return bits;
}
inline void store_single(uint32_t address, uint64_t source) {
    store(address,single_bits(source),4);
}
void store_vector_left(uint32_t, const PPCVRegister&);
void store_vector_right(uint32_t, const PPCVRegister&);
PPCVRegister compare_bounds(const PPCVRegister&, const PPCVRegister&);
PPCVRegister unpack_half(const PPCVRegister&, unsigned);
void initialize_functions();
void initialize_imports();
void initialize_context(PPCContext&);
void initialize_image_protection(uint32_t header, uint32_t header_size, uint32_t image_base, uint32_t image_size);
void resource_coherency(uint32_t resource, uint32_t address, uint32_t size);
void shader_created(uint32_t object);
void texture_created(int32_t status, uint32_t output);
#if CORE_FAST_GUEST_MEMORY
namespace fast {
__forceinline void store_single(uint8_t* base, uint32_t address, uint64_t source) {
    store_u32(base,address,single_bits(source));
}
}
#endif
}
#if CORE_FAST_GUEST_MEMORY && defined(CORE_GUEST_CODE)
// Generated code spells these helpers core::name(address, ...); in guest translation units only,
// route them to the inline primitives with the in-scope PPC_FUNC `base`. Defined after every
// declaration above so the out-of-line helpers keep their names for host code.
#define store_vector(address,value) fast::store_vector(base,address,value)
#define store_vector_left(address,value) fast::store_vector_left(base,address,value)
#define store_vector_right(address,value) fast::store_vector_right(base,address,value)
#define store_single(address,source) fast::store_single(base,address,source)
#define zero(address,length) fast::zero(base,address,length)
#endif

// Register-reference ABI: these operands must survive register localization.
void RaceDispatchMidAsmHook(PPCRegister&);
void HelperDispatchMidAsmHook(PPCRegister&);
void RaceWaitMidAsmHook(PPCRegister&);
void RaceWaitDoneMidAsmHook(PPCRegister&);
void RaceWorkerDoneMidAsmHook();
bool ReachKeepsSteeringMidAsmHook();
void WorkerCycleMidAsmHook();
