// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime.h"
#include "guest_services.h"
#include <Windows.h>
#include <cstdio>
#include <cstdlib>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
namespace core {
#include "avatar_imports.inc"
}
template<class F> static void rejects(F&& f) {
    bool threw=false;
    try { f(); } catch (const std::exception&) { threw=true; }
    CHECK(threw);
}

static void test_avatar_awards(GuestMemory& memory,uint32_t handle,const std::shared_ptr<void>& event) {
    for (uint32_t i=0;i<65;++i) { core::store(0x1800+i*8,i,4); core::store(0x1804+i*8,1000+i,4); }
    core::store(0x1ff8,3,4); core::store(0x1ffc,42,4);
    struct AwardCase { uint32_t buffer,bytes,count,list; };
    for (auto start:{core::message_start,core::message_start_extended})
        for (uint32_t overlapped:{0u,0x1600u})
            for (const auto& item:{AwardCase{0x1400,8,2,0x1800},AwardCase{0x1400,8,65,0x1800},
                    AwardCase{0,8,0,0},AwardCase{0x2000,8,0,0},AwardCase{0x1ffc,8,0,0},
                    AwardCase{0xfffffffc,8,0,0},AwardCase{0x1400,7,2,0x1800},
                    AwardCase{0x1400,8,2,0},AwardCase{0x1400,8,2,0x2000},
                    AwardCase{0x1400,8,2,0x1ff8},AwardCase{0x1400,8,2,0xfffffffc}}) {
                core::store(0x1400,item.count,4); core::store(0x1404,item.list,4);
                std::memset(memory.base()+0x1600,0xa5,0x1c);
                core::store(0x160c,handle,4); core::store(0x1610,0,4);
                CHECK(ResetEvent(event.get()));
                PPCContext ctx{}; ctx.r3.u64=0xfb; ctx.r4.u64=0xb0071; ctx.r5.u64=overlapped;
                ctx.r6.u64=item.buffer; ctx.r7.u64=item.bytes;
                start(ctx); CHECK(ctx.r3.u64==(overlapped ? 997u : 0u));
                CHECK(core::load(0x1400,4)==item.count && core::load(0x1404,4)==item.list);
                if (overlapped) {
                    CHECK(core::load(0x1600,8)==0 && core::load(0x1618,4)==0);
                    CHECK(core::load(0x1608,4)==0xa5a5a5a5 && core::load(0x1614,4)==0xa5a5a5a5);
                    CHECK(core::load(0x160c,4)==handle && core::load(0x1610,4)==0);
                } else CHECK(core::load(0x1600,8)==0xa5a5a5a5a5a5a5a5 && core::load(0x1618,4)==0xa5a5a5a5);
                CHECK(WaitForSingleObject(event.get(),0)==(overlapped ? WAIT_OBJECT_0 : WAIT_TIMEOUT));
            }
    std::puts("Avatar award messages passed: overlapped=997 synchronous=0 (both routes)");
}

void test_avatar_imports() {
    const uint32_t expected=0x10000;
    GuestMemory memory; memory.commit(0x1000,0x1000);
    auto* previous=guest_thread;
    GuestThreadState thread{}; thread.memory=&memory; guest_thread=&thread;
    std::memset(memory.base()+0x1000,0xa5,0x1000);
    PPCContext ctx{}; ctx.r3.u64=0x123456789abcdef0; ctx.r4.u64=0x1100;
    core::avatar_initialize(ctx); CHECK(ctx.r3.u64==0xffffffff && core::load(0x1100,8)==0xa5a5a5a5a5a5a5a5);
    ctx.r3.u64=0x123456789abcdef0; core::avatar_shutdown(ctx); CHECK(ctx.r3.u64==0x123456789abcdef0);
    core::avatar_body(ctx); CHECK(ctx.r3.u64==1);

    ctx={}; ctx.r4.u64=0x1100; ctx.r5.u64=0x1104;
    core::avatar_assets_size(ctx); CHECK(ctx.r3.u64==0);
    CHECK(core::load(0x1100,4)==expected && core::load(0x1104,4)==expected);
    ctx={}; core::avatar_assets_size(ctx); CHECK(ctx.r3.u64==0);
    ctx.r4.u64=0x1101; core::avatar_assets_size(ctx); CHECK(core::load(0x1101,4)==expected);
    ctx.r4.u64=0x1fff; rejects([&] { core::avatar_assets_size(ctx); });
    ctx.r4.u64=0xfffffffe; rejects([&] { core::avatar_assets_size(ctx); });

    ctx={}; ctx.r6.u64=0x1200; ctx.r7.u64=0x1300;
    core::avatar_assets(ctx); CHECK(ctx.r3.u64==0 && core::load(0x1300,4)==0x1310);
    for (uint32_t at=0x1304;at<0x1320;at+=4) CHECK(core::load(at,4)==0);
    CHECK(core::load(0x12fc,4)==0xa5a5a5a5 && core::load(0x1320,4)==0xa5a5a5a5);
    CHECK(core::load(0x1200,8)==0xa5a5a5a5a5a5a5a5);
    ctx={}; core::avatar_assets(ctx); CHECK(ctx.r3.u64==0);
    ctx.r7.u64=0x1ff0; rejects([&] { core::avatar_assets(ctx); });
    ctx.r7.u64=0xfffffff0; rejects([&] { core::avatar_assets(ctx); });

    ctx={}; ctx.r4.u64=0x1400; core::avatar_manifest(ctx);
    CHECK(ctx.r3.u64==0 && core::load(0x1400,8)==0xa5a5a5a5a5a5a5a5);
    ctx={}; ctx.r3.u64=0x1500; ctx.r5.u64=0; core::event_create(ctx); CHECK(ctx.r3.u64==0);
    const uint32_t handle=uint32_t(core::load(0x1500,4));
    const auto event=core::retain_native_event(handle); CHECK(event);
    core::store(0x1610,0,4); core::store(0x160c,handle,4);
    ctx={}; ctx.r4.u64=0x1400; ctx.r5.u64=0x1600;
    core::avatar_manifest(ctx); CHECK(ctx.r3.u64==0);
    CHECK(core::load(0x1600,8)==0 && core::load(0x1618,4)==0);
    CHECK(core::load(0x1608,4)==0xa5a5a5a5 && core::load(0x1614,4)==0xa5a5a5a5);
    CHECK(core::load(0x1400,8)==0xa5a5a5a5a5a5a5a5);
    CHECK(WaitForSingleObject(event.get(),0)==WAIT_OBJECT_0);
    core::store(0x1610,1,4); rejects([&] { core::avatar_manifest(ctx); });
    core::store(0x1610,0,4); core::store(0x160c,0x1234,4); rejects([&] { core::avatar_manifest(ctx); });
    core::store(0x160c,0,4); core::avatar_manifest(ctx); CHECK(ctx.r3.u64==0);
    ctx.r5.u64=0x1ff0; rejects([&] { core::avatar_manifest(ctx); });
    test_avatar_awards(memory,handle,event);
    ctx.r3.u64=handle; CHECK(core::close_native_object(ctx) && ctx.r3.u64==0);
    guest_thread=previous;
    std::puts("Avatar import contracts passed");
}
