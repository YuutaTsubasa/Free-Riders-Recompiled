// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from upstream's src/diagnostic_main.cpp (GPL-3.0-or-later): offline, no-model profile.
static void avatar_initialize(PPCContext& ctx) { ctx.r3.u64=0xffffffff; }
static void avatar_shutdown(PPCContext&) {}
// Upstream diagnostic_main.cpp: the character ring asks which body the local Avatar has, even with no avatar system; 1 is male.
static void avatar_body(PPCContext& ctx) { ctx.r3.u64=1; }
static void avatar_assets(PPCContext& ctx) {
    const uint32_t data=ctx.r7.u32;
    if (data) {
        if (!guest_thread->memory->is_committed(data,32)) throw std::runtime_error("invalid avatar asset output");
        zero(data,32); store(data,data+16,4);
    }
    ctx.r3.u64=0;
}
static void avatar_assets_size(PPCContext& ctx) {
    static const uint32_t bytes=[] {
        const char* text=std::getenv("SFR_AVATAR_ASSET_BYTES");
        const unsigned long value=text ? std::strtoul(text,nullptr,0) : 0x10000;
        return uint32_t(value ? value : 0x10000);
    }();
    for (const uint32_t output:{ctx.r4.u32,ctx.r5.u32}) {
        if (!output) continue;
        if (!guest_thread->memory->is_committed(output,4)) throw std::runtime_error("invalid avatar size output");
        store(output,bytes,4);
    }
    ctx.r3.u64=0;
}
static void avatar_manifest(PPCContext& ctx) {
    if (ctx.r5.u32) complete_overlapped(ctx.r5.u32,0);
    ctx.r3.u64=0;
}
