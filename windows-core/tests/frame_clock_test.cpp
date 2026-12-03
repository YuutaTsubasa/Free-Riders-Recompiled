// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime.h"
#include <bit>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)

void test_frame_clock(GuestMemory& memory) {
    memory.commit(0x90010000,0x5000);
    core::store(0x90010000,0x58455832,4); core::store(0x90010008,0x5000,4); core::store(0x90010010,0x200,4);
    core::store(0x90010200,0x1b4,4); core::store(0x90010204,0x30000,4);
    core::store(0x90010310,0x82000000,4); core::store(0x90010380,2,4);
    core::store(0x90010384,0x11,4); core::store(0x9001039c,0x22,4);
    core::initialize_image_protection(0x90010000,0x5000,0x82000000,0x30000);
    CHECK(memory.protection(0x82000000)==2 && memory.protection(0x8200ffff)==2 && memory.protection(0x82010000)==4);
    core::store(0x9001039c,0x32,4);
    bool invalid=false;
    try { core::initialize_image_protection(0x90010000,0x5000,0x82000000,0x30000); } catch (const std::runtime_error&) { invalid=true; }
    CHECK(invalid && memory.protection(0x82010000)==4);
    // Synthetic inputs exercise the original clock; no game-loop timing hook is installed.
    memory.commit(0x83E52000,0x1000);
    memory.commit(0x82176000,0x1000);
    memory.commit(0x82183000,0x1000);
    memory.commit(0x82196000,0x1000);
    core::store(0x83E52F40,1,4);
    core::store(0x83E52EB0+44,0x2900,4);
    core::store(0x82183DB4,0,4);
    core::store(0x82176278,0x3f800000,4);
    core::store(0x82196A34,0x3c888889,4);
    core::store(0x82196AF4,0x447a0000,4);
    constexpr uint32_t clock=0x2a00;
    core::store(clock+4,0x3f800000,4);
    core::store(clock+20,0x3f800000,4);
    core::store(clock+28,16666,4);
    PPCContext ctx{};
    core::initialize_context(ctx);
    ctx.r1.u64=0x7000;
    for (uint32_t interval:{1000u,33333u}) {
        core::store(0x2904,interval,4);
        ctx.r3.u64=clock; sub_824B1588(ctx,memory.base());
        CHECK(core::load(clock+40,4)==0x3f800000);
        CHECK(core::load(clock+36,4)==0x3c888889);
        CHECK(core::load(clock+52,4)==std::bit_cast<uint32_t>(float(interval/16666+1)));
    }
    core::store(clock+4,0,4);
    ctx.r3.u64=clock; sub_824B1588(ctx,memory.base());
    CHECK(core::load(clock+40,4)==std::bit_cast<uint32_t>(3.0f));
    CHECK(core::load(clock+36,4)==std::bit_cast<uint32_t>(3.0f*(1.0f/60.0f)));
}
