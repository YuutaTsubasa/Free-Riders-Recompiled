#pragma once
// Fast guest memory primitives for the raw and versioned backends (CORE_FAST_MEMORY=ON).
//
// Every primitive takes the flat guest base that generated code already receives as the
// PPC_FUNC parameter, so an access is one address computation, one volatile host access and
// a byte swap. Why the checks of GuestMemory::load_scalar/store_scalar can be dropped here:
// - Range: GuestMemory reserves 4 GiB plus fast_guard_size never-committed bytes, so the at
//   most 7 bytes a scalar can run past 0xFFFFFFFF land in reserved memory and fault, like any
//   other uncommitted guest page, instead of reaching unrelated host memory.
// - Granule crossing: in these backends the slow path (GuestMemory::read/write) is validate +
//   memcpy with no stripe lock or version update, so it is the same plain access.
// - Alignment: accesses use 1-byte-aligned types, so unaligned addresses are well defined and
//   compile to the same single x86 mov; volatile keeps every access, its width and its order.
// Reservation (lwarx/stwcx.) stays on GuestMemory::load_reserved/store_conditional.
#include <cstdint>
#include <cstring>
#include <immintrin.h>
#include <stdexcept>

namespace core::fast {
typedef uint16_t __attribute__((aligned(1))) unaligned_u16;
typedef uint32_t __attribute__((aligned(1))) unaligned_u32;
typedef uint64_t __attribute__((aligned(1))) unaligned_u64;

__forceinline uint8_t load_u8(const uint8_t* base, uint32_t address) {
    return *reinterpret_cast<const volatile uint8_t*>(base+address);
}
__forceinline uint16_t load_u16(const uint8_t* base, uint32_t address) {
    return __builtin_bswap16(*reinterpret_cast<const volatile unaligned_u16*>(base+address));
}
__forceinline uint32_t load_u32(const uint8_t* base, uint32_t address) {
    return __builtin_bswap32(*reinterpret_cast<const volatile unaligned_u32*>(base+address));
}
__forceinline uint64_t load_u64(const uint8_t* base, uint32_t address) {
    return __builtin_bswap64(*reinterpret_cast<const volatile unaligned_u64*>(base+address));
}
__forceinline void store_u8(uint8_t* base, uint32_t address, uint8_t value) {
    *reinterpret_cast<volatile uint8_t*>(base+address)=value;
}
__forceinline void store_u16(uint8_t* base, uint32_t address, uint16_t value) {
    *reinterpret_cast<volatile unaligned_u16*>(base+address)=__builtin_bswap16(value);
}
__forceinline void store_u32(uint8_t* base, uint32_t address, uint32_t value) {
    *reinterpret_cast<volatile unaligned_u32*>(base+address)=__builtin_bswap32(value);
}
__forceinline void store_u64(uint8_t* base, uint32_t address, uint64_t value) {
    *reinterpret_cast<volatile unaligned_u64*>(base+address)=__builtin_bswap64(value);
}
// stvx/stvx128: the value is already in guest byte order; one 16-byte volatile store.
template<class Vector> __forceinline void store_vector(uint8_t* base, uint32_t address, const Vector& value) {
    static_assert(sizeof(Vector)==16);
    __m128i bits;
    std::memcpy(&bits,&value,sizeof(bits));
    *reinterpret_cast<volatile __m128i_u*>(base+address)=bits;
}
// stvlx/stvrx: same byte order and store order as core::store_vector_left/right.
template<class Register> __forceinline void store_vector_left(uint8_t* base, uint32_t address, const Register& value) {
    for (unsigned i=0;i<16-(address&15);++i) store_u8(base,address+i,value.u8[15-i]);
}
template<class Register> __forceinline void store_vector_right(uint8_t* base, uint32_t address, const Register& value) {
    for (unsigned i=0;i<(address&15);++i) store_u8(base,address-i-1,value.u8[i]);
}
// dcbz/dcbz128: generated callers pass a constant 32 or 128 and a block-aligned address.
__forceinline void zero(uint8_t* base, uint32_t address, unsigned length) {
    if (length>128) throw std::invalid_argument("invalid cache zero length");
    unsigned offset=0;
    for (;offset+16<=length;offset+=16)
        *reinterpret_cast<volatile __m128i_u*>(base+address+offset)=_mm_setzero_si128();
    for (;offset<length;++offset) *reinterpret_cast<volatile uint8_t*>(base+address+offset)=0;
}
}
