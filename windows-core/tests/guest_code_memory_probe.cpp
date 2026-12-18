// Compiled with CORE_GUEST_CODE, like the generated guest library, and spelled like generated code:
// with CORE_FAST_MEMORY the memory macros and core:: store helpers below take the inline fast path.
#include "runtime.h"

PPC_FUNC(guest_code_memory_probe) {
	PPC_FUNC_PROLOGUE();
	uint32_t ea{};
	PPC_STORE_U64(ctx.r3.u32 + 0, ctx.r4.u64);
	PPC_STORE_U64(ctx.r3.u32 + 9, ctx.r4.u64);
	PPC_STORE_U32(ctx.r3.u32 + 126, ctx.r4.u32);
	PPC_STORE_U16(ctx.r3.u32 + 19, ctx.r4.u16);
	PPC_STORE_U8(ctx.r3.u32 + 22, ctx.r4.u8);
	ctx.r5.u64 = PPC_LOAD_U64(ctx.r3.u32 + 0);
	ctx.r6.u64 = PPC_LOAD_U64(ctx.r3.u32 + 9);
	ctx.r7.u64 = PPC_LOAD_U32(ctx.r3.u32 + 126);
	ctx.r8.u64 = PPC_LOAD_U16(ctx.r3.u32 + 19);
	ctx.r9.u64 = PPC_LOAD_U8(ctx.r3.u32 + 22);
	core::store_vector(uint32_t(((ctx.r3.u32 + 32) & ~0xF)), simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)ctx.v1.u8), simde_mm_load_si128((simde__m128i*)VectorMaskL)));
	ea = ctx.r3.u32 + 53;
	core::store_vector_left(ea, ctx.v1);
	ea = ctx.r3.u32 + 75;
	core::store_vector_right(ea, ctx.v1);
	core::store_single(uint32_t(ctx.r3.u32 + (96)), ctx.f1.u64);
	core::store_single(uint32_t(ctx.r3.u32 + (100)), ctx.f2.u64);
	core::zero(uint32_t(((ctx.r3.u32 + 256) & ~127)), 128);
	core::zero(uint32_t(((ctx.r3.u32 + 416) & ~31)), 32);
}
