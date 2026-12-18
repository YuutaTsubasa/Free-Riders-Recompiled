// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime.h"
#include "guest_services.h"
#include <bit>
#include <chrono>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
static void test_menu_services(GuestMemory& memory) {
    PPCContext ctx{};
    const auto create=[&](uint64_t mask,uint32_t version) {
        ctx={}; ctx.r3.u64=mask; ctx.r4.u64=version;
        __imp__XamNotifyCreateListener(ctx,memory.base()); return ctx.r3.u32;
    };
    const auto close=[&](uint32_t handle) {
        ctx={}; ctx.r3.u64=handle; __imp__NtClose(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    };
    const auto next=[&](uint32_t handle,uint32_t match=0,uint32_t parameter=0x1704) {
        ctx={}; ctx.r3.u64=handle; ctx.r4.u64=match; ctx.r5.u64=0x1700; ctx.r6.u64=parameter;
        __imp__XNotifyGetNext(ctx,memory.base()); return ctx.r3.u32;
    };
    core::store(0x1710,0,8);
    const auto wait=[&](uint32_t handle) {
        ctx={}; ctx.r3.u64=handle; ctx.r4.u64=1; ctx.r6.u64=0x1710;
        __imp__NtWaitForSingleObjectEx(ctx,memory.base()); return ctx.r3.u32;
    };
    if (!memory.is_committed(0x83E53000,0x1000)) memory.commit(0x83E53000,0x1000);
    const auto updates=[&](uint32_t count) { core::store(0x83E5385C,uint32_t(core::load(0x83E5385C,4))+count,4); };
    const uint32_t first=create(1,0), second=create(1,6), other=create(2,0), high=create(uint64_t{1}<<63,10);
    CHECK(wait(first)==0x102);
    __imp__XamShowNuiSigninUI(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    CHECK(wait(first)==0 && next(first)==1 && core::load(0x1700,4)==9 && core::load(0x1704,4)==1);
    // The close waits 10 title updates after the open drained; the listener stays signaled meanwhile.
    CHECK(wait(first)==0 && next(first)==0 && core::load(0x1700,8)==0 && wait(first)==0);
    updates(5);
    CHECK(next(first)==0 && next(first)==0 && wait(first)==0);
    CHECK(next(second)==1 && core::load(0x1704,4)==1); // Listeners drain independently.
    updates(5);
    CHECK(next(first)==0 && core::load(0x1700,8)==0 && wait(first)==0);
    CHECK(next(first)==1 && core::load(0x1704,4)==0 && wait(first)==0x102);
    CHECK(next(first)==0 && next(other)==0);
    CHECK(next(second)==0); // Drained five updates later, so its close is still held.
    updates(5);
    CHECK(next(second)==0 && next(second)==1 && core::load(0x1704,4)==0);
    core::notification_publish(0x10009,42);
    CHECK(next(first)==0 && next(second,9)==0 && wait(second)==0);
    CHECK(next(second,0x10009,0)==1 && core::load(0x1700,4)==0x10009);
    core::notification_publish(0xfe0a0009,99);
    CHECK(next(high)==1 && core::load(0x1704,4)==99);
    core::notification_publish(9,7);
    CHECK(next(first,0,0x1700)==1 && core::load(0x1700,4)==7); // Aliasing outputs follows upstream order.
    CHECK(next(second)==1);
    core::notification_publish(9,8);
    ctx={}; ctx.r3.u64=first; ctx.r5.u64=0x1700; ctx.r6.u64=0xfffffff0;
    bool rejected=false;
    try { __imp__XNotifyGetNext(ctx,memory.base()); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected && next(first)==1 && core::load(0x1704,4)==8 && next(second)==1);
    for (auto panel:{__imp__XamShowNuiGuideUI,__imp__XamShowNuiFriendsUI,
                    __imp__XamShowNuiPartyUI,__imp__XamShowNuiGamerCardUIForXUID}) {
        panel(ctx,memory.base()); CHECK(ctx.r3.u32==0);
        for (uint32_t listener:{first,second}) CHECK(next(listener)==1 && core::load(0x1704,4)==1);
        updates(10);
        for (uint32_t listener:{first,second})
            CHECK(next(listener)==0 && next(listener)==1 && core::load(0x1704,4)==0);
    }
    for (auto panel:{__imp__XamShowNuiTroubleshooterUI,__imp__XamShowNuiControllerRequiredUI,__imp__XamIsUIActive}) {
        panel(ctx,memory.base()); CHECK(ctx.r3.u32==0 && next(first)==0);
    }
    close(first); close(second); close(other); close(high);
    rejected=false;
    try { next(first); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected);
    const uint32_t full=create(1,0);
    for (unsigned i=0;i<4096;++i) core::notification_publish(9,i,true);
    rejected=false;
    try { core::notification_publish(9,4096,true); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected && next(full)==0); // Nothing drained, so nothing waits for frames.
    for (unsigned i=0;i<4096;++i) CHECK(next(full)==1 && core::load(0x1704,4)==i);
    CHECK(next(full)==0); close(full);
    const uint32_t queued=create(1,0);
    for (unsigned i=0;i<4096;++i) core::notification_publish(9,i);
    rejected=false;
    try { core::notification_publish(9,4096); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected && next(queued)==1 && core::load(0x1704,4)==0);
    close(queued); // Closing a signaled listener discards its pending queue.
    rejected=false;
    try { core::notification_publish(0,0); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected);

    ctx={}; ctx.r3.u64=0x1740; ctx.r5.u64=0;
    __imp__NtCreateEvent(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    const uint32_t event=uint32_t(core::load(0x1740,4));
    const uint8_t zeros[0x100]{};
    memory.write(0x1800,zeros,sizeof(zeros)); memory.write(0x1900,zeros,0x1c);
    core::store(0x190c,event,4); core::store(0x1918,0xdeadbeef,4);
    core::store(0x1854,0x1920,4); core::store(0x185c,0x1900,4);
    core::store(0x1930,0x1940,4); core::store(0x1934,0x1960,4);
    const auto wide=[&](uint32_t at,const char* text) {
        for (unsigned i=0;;++i) { core::store(at+i*2,uint8_t(text[i]),2); if (!text[i]) break; }
    };
    wide(0x1940,"Sign in"); wide(0x1960,"Continue");
    ctx={}; ctx.r1.u64=0x1800; ctx.r7.u64=2; ctx.r8.u64=0x1930;
    __imp__XamShowNuiMessageBoxUI(ctx,memory.base());
    CHECK(ctx.r3.u32==997 && core::load(0x1920,4)==1 && core::load(0x1900,8)==0);
    CHECK(core::load(0x1918,4)==0 && wait(event)==0);
    ctx={}; ctx.r3.u64=event; __imp__NtClearEvent(ctx,memory.base());
    core::store(0x1920,0xdeadbeef,4); core::store(0x1910,0x82200000,4);
    ctx={}; ctx.r1.u64=0x1800; ctx.r7.u64=2; ctx.r8.u64=0x1930;
    rejected=false;
    try { __imp__XamShowNuiMessageBoxUI(ctx,memory.base()); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected && core::load(0x1920,4)==0xdeadbeef && wait(event)==0x102);
    core::store(0x1910,0,4);
    ctx={}; ctx.r1.u64=0x1800; ctx.r6.u64=2; ctx.r7.u64=0x1930; ctx.r8.u64=1;
    __imp__XamShowMessageBoxUIEx(ctx,memory.base());
    CHECK(ctx.r3.u32==997 && core::load(0x1920,4)==1 && wait(event)==0);
    core::store(0x185c,0,4);
    ctx={}; ctx.r1.u64=0x1800; ctx.r7.u64=2; ctx.r8.u64=0x1930; ctx.r9.u64=99;
    __imp__XamShowNuiMessageBoxUI(ctx,memory.base()); CHECK(ctx.r3.u32==0 && core::load(0x1920,4)==1);
    ctx={}; ctx.r8.u64=0x1920; ctx.r9.u64=0x1900;
    __imp__XamShowNuiDeviceSelectorUI(ctx,memory.base()); CHECK(ctx.r3.u32==997 && core::load(0x1920,4)==1);

    core::store(0x1920,UINT64_MAX,8);
    ctx={}; ctx.r5.u64=0x1920; __imp__XamUserGetXUID(ctx,memory.base());
    CHECK(ctx.r3.u32==0x525 && core::load(0x1920,8)==UINT64_MAX);
    ctx.r3.u64=0; __imp__XamUserCheckPrivilege(ctx,memory.base());
    CHECK(ctx.r3.u32==0x525 && core::load(0x1920,4)==1);
    __imp__XamUserGetSigninState(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    core::store(0x1920,0xdeadbeef,4);
    ctx={}; ctx.r4.u64=0x1920; ctx.r5.u64=16; __imp__XamUserGetName(ctx,memory.base());
    CHECK(ctx.r3.u32==0x525 && core::load(0x1920,4)==0xdeadbeef);
    // Storage-only bindings remain absent when the profile is off, including their original failure text.
    for (const auto& entry:std::initializer_list<std::pair<uint32_t,const char*>>{
        {604,"XamContentCreateEnumerator"},{605,"XamContentCreateDeviceEnumerator"},
        {606,"XamContentGetDeviceData"},{592,"XamEnumerate"},
        {223,"NtOpenFile"},{255,"NtWriteFile"},{219,"NtFlushBuffersFile"}}) {
        ctx={}; ctx.r3.u64=0x12345678; bool missing=false;
        try { core::import(ctx,entry.first<300 ? "xboxkrnl.exe" : "xam.xex",entry.first); }
        catch (const std::runtime_error& error) { missing=std::string(error.what())==std::string("unimplemented import: __imp__")+entry.second; }
        CHECK(missing && ctx.r3.u32==0x12345678);
    }
    core::store(0x1930,0x40060001,4); core::store(0x1934,0x10000002,4);
    core::store(0x1854,0,4);
    ctx={}; ctx.r1.u64=0x1800; ctx.r7.u64=2; ctx.r8.u64=0x1930; ctx.r9.u64=0x1920;
    __imp__XamUserReadProfileSettings(ctx,memory.base());
    CHECK(ctx.r3.u32==122 && core::load(0x1920,4)==94);
    core::store(0x1a00,0xdeadbeef,4); ctx.r10.u64=0x1a00;
    __imp__XamUserReadProfileSettings(ctx,memory.base());
    CHECK(ctx.r3.u32==0x65b && core::load(0x1a00,4)==0xdeadbeef);
    core::store(0x1854,0x1900,4);
    __imp__XamUserReadProfileSettings(ctx,memory.base());
    CHECK(ctx.r3.u32==997 && core::load(0x1900,4)==0x65b);
    ctx.r5.u64=1; rejected=false;
    try { __imp__XamUserReadProfileSettings(ctx,memory.base()); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected);
    ctx={}; ctx.r1.u64=0x1800; ctx.r7.u64=0x1920; ctx.r8.u64=0x1924;
    __imp__XamContentCreateEx(ctx,memory.base());
    CHECK(ctx.r3.u32==997 && core::load(0x1900,4)==0x525 && core::load(0x1920,4)==94);
    ctx.r3.u64=0xff; rejected=false;
    try { __imp__XamContentCreateEx(ctx,memory.base()); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected && core::load(0x1900,4)==0x525);
    ctx={}; ctx.r7.u64=0x1900; __imp__XamContentGetCreator(ctx,memory.base());
    CHECK(ctx.r3.u32==997 && core::load(0x1900,4)==0x525);
    memory.write(0x1930,"save",5); ctx={}; ctx.r3.u64=0x1930;
    __imp__XamContentClose(ctx,memory.base()); CHECK(ctx.r3.u32==2);
    ctx.r3.u64=1; __imp__XamContentGetDeviceState(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    ctx.r3.u64=2; __imp__XamContentGetDeviceState(ctx,memory.base()); CHECK(ctx.r3.u32==0x48f);
    ctx={}; ctx.r3.u64=0x1740; ctx.r6.u64=2;
    __imp__NtCreateSemaphore(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    const uint32_t semaphore=uint32_t(core::load(0x1740,4));
    const auto release=[&](uint32_t handle,int32_t adjustment,uint32_t output=0x1920) {
        ctx={}; ctx.r3.u64=handle; ctx.r4.s64=adjustment; ctx.r5.u64=output;
        __imp__NtReleaseSemaphore(ctx,memory.base()); return ctx.r3.u32;
    };
    CHECK(wait(semaphore)==0x102);
    CHECK(release(semaphore,1)==0 && core::load(0x1920,4)==0);
    CHECK(release(semaphore,1)==0 && core::load(0x1920,4)==1);
    CHECK(release(semaphore,1)==0xc0000047 && core::load(0x1920,4)==1);
    CHECK(wait(semaphore)==0 && wait(semaphore)==0 && wait(semaphore)==0x102);
    CHECK(release(semaphore,0)==0xc000000d && release(semaphore,-1)==0xc000000d);
    CHECK(release(event,1)==0xc0000024 && release(0,1)==0xc0000008);
    rejected=false;
    try { release(semaphore,1,0xfffffff0); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected && wait(semaphore)==0x102);
    CHECK(release(semaphore,2,0)==0 && wait(semaphore)==0 && wait(semaphore)==0);
    close(semaphore);
    close(event);
}
void test_guest_services(GuestMemory& memory) {
    test_menu_services(memory);
    {
        core::MovieFinishProgress movie;
        CHECK(!movie.ready(UINT64_MAX));
        movie.observe(0x166600E8); movie.observe(0x80004005); movie.observe(0x16660026);
        CHECK(movie.successful==0 && !movie.ready(10001));
        movie.observe(0);
        CHECK(!movie.ready(10000) && movie.ready(10001));
        for (unsigned i=1;i<30;++i) movie.observe(0);
        CHECK(!movie.ready(0));
        movie.observe(0); CHECK(movie.ready(0));
        movie.observe(0); CHECK(movie.successful==31);
        core::store(0x1800,0x1900,4); core::store(0x1814,1,1);
        core::store(0x1950,0x8243A820,4);
        PPCContext forwarded{}; forwarded.r3.u64=0x1800; forwarded.r4.u64=5;
        forwarded.r5.u64=0x12345678; forwarded.lr=0x87654320;
        sub_82817B48(forwarded,memory.base());
        // MOVIE1: the player is forwarded with flag bit 0 cleared (wait for a decoded frame) unless CORE_MOVIE_NONBLOCKING=1.
        CHECK(forwarded.r3.u32==6 && forwarded.r4.u32==4 && forwarded.r5.u32==0x12345678);
        CHECK(forwarded.r10.u32==0x8243A820 && forwarded.lr==0x87654320);
    }

    PPCContext avatar{}; avatar.r3.u64=4; avatar.r6.u64=0x1800;
    core::store(0x1800,0x12345678,4); __imp__XamAvatarInitialize(avatar,memory.base());
    CHECK(avatar.r3.u32==0xffffffff && avatar.r6.u32==0x1800 && core::load(0x1800,4)==0x12345678);
    avatar.r3.u64=0x1234; __imp__XamAvatarShutdown(avatar,memory.base());
    CHECK(avatar.r3.u32==0x1234 && core::load(0x1800,4)==0x12345678);
    {
        PPCContext input{};
        core::store(0x1800,UINT64_MAX,8); core::store(0x1808,UINT64_MAX,8);
        input.r4.u64=1; input.r5.u64=0x1800; core::input_state(input);
        CHECK(input.r3.u32==0 && core::load(0x1800,8)==0 && core::load(0x1808,8)==0);
        core::store(0x1800,0x12345678,4);
        input.r3.u64=1; core::input_state(input);
        CHECK(input.r3.u32==0x48f && core::load(0x1800,4)==0x12345678);
        input.r3.u64=0; input.r4.u64=2; bool invalid=false;
        try { core::input_state(input); } catch (const std::runtime_error&) { invalid=true; }
        CHECK(invalid && core::load(0x1800,4)==0x12345678);
        input.r3.u64=0; input.r4.u64=0; core::input_vibration(input);
        CHECK(input.r3.u32==0 && core::load(0x1800,4)==0x12345678);
        input.r3.u64=3; core::input_vibration(input); CHECK(input.r3.u32==0x48f);
        input={}; input.r4.u64=0x1800; input.r5.u64=0x1804; input.r6.u64=0x1808;
        __imp__HidReadKeys(input,memory.base());
        CHECK(input.r3.u32==0xc000009d && core::load(0x1800,4)==0x12345678);
        core::store(0x1810,UINT64_MAX,8);
        for (uint32_t flags:{0u,1u,2u,0x100u}) {
            input={}; input.r3.u64=0x1800; input.r4.u64=flags; input.r5.u64=0x1810;
            __imp__XamInputGetKeystrokeEx(input,memory.base());
            CHECK(input.r3.u32==(flags==2 ? 0x48f : 0x10d2));
            CHECK(core::load(0x1800,4)==0x12345678 && core::load(0x1810,8)==UINT64_MAX);
        }
        input={}; input.r7.u64=0x1800; input.r8.u64=0x1810;
        __imp__XamContentOpenFile(input,memory.base());
        CHECK(input.r3.u32==2 && core::load(0x1800,4)==0x12345678 && core::load(0x1810,8)==UINT64_MAX);
        input.r9.u64=0x1810; invalid=false;
        try { __imp__XamContentOpenFile(input,memory.base()); } catch (const std::runtime_error&) { invalid=true; }
        CHECK(invalid);
        input.r3.u64=0x12345678; input.r4.u64=0x87654321;
        __imp__KeEnterCriticalRegion(input,memory.base()); __imp__KeLeaveCriticalRegion(input,memory.base());
        CHECK(input.r3.u64==0x12345678 && input.r4.u64==0x87654321);
        __imp__ExRegisterTitleTerminateNotification(input,memory.base());
        CHECK(input.r3.u64==0x12345678 && input.r4.u64==0x87654321);
    }
    PPCContext ctx{};
    ctx.r3.u64=1; __imp__XamUserGetSigninState(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    ctx.r4.u64=0; __imp__XamUserGetName(ctx,memory.base()); CHECK(ctx.r3.u32==0x525);
    __imp__XamGetSystemVersion(ctx,memory.base()); CHECK(ctx.r3.u32==0x20308000);
    __imp__XGetGameRegion(ctx,memory.base()); CHECK(ctx.r3.u32==0xff);
    ctx.r3.u64=0x1500; core::store(0x1518,0x12345678,4);
    __imp__XamNuiGetDeviceStatus(ctx,memory.base());
    for (unsigned i=0;i<6;++i) CHECK(core::load(0x1500+i*4,4)==0);
    CHECK(core::load(0x1518,4)==0x12345678);
    ctx={}; ctx.r3.u64=3; ctx.r4.u64=9; ctx.r5.u64=0x1500; ctx.r6.u64=4; ctx.r7.u64=0x1510;
    __imp__ExGetXConfigSetting(ctx,memory.base());
    CHECK(ctx.r3.u32==0 && core::load(0x1500,4)==1 && core::load(0x1510,2)==4);
    ctx.r3.u64=3; ctx.r6.u64=3; __imp__ExGetXConfigSetting(ctx,memory.base());
    CHECK(ctx.r3.u32==0xc0000023 && core::load(0x1500,4)==1 && core::load(0x1510,2)==0);
    ctx.r3.u64=3; ctx.r4.u64=14; ctx.r6.u64=1;
    __imp__ExGetXConfigSetting(ctx,memory.base());
    CHECK(ctx.r3.u32==0 && core::load(0x1500,1)==103 && core::load(0x1510,2)==1);
    memory.write(0x1600,"abc",3);
    ctx={}; ctx.r3.u64=0x1650; ctx.r4.u64=4; ctx.r5.u64=0x1690; ctx.r6.u64=0x1600; ctx.r7.u64=3;
    __imp__RtlMultiByteToUnicodeN(ctx,memory.base());
    CHECK(ctx.r3.u32==0 && core::load(0x1650,4)==0x00610062 && core::load(0x1690,4)==4);
    core::store(0x1600,0x80,1); ctx.r3.u64=0x1650;
    bool rejected=false;
    try { __imp__RtlMultiByteToUnicodeN(ctx,memory.base()); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected && core::load(0x1650,4)==0x00610062);
    ctx={}; ctx.r3.u64=1; ctx.r4.u64=0; __imp__XamNotifyCreateListener(ctx,memory.base());
    const auto listener=ctx.r3.u32; CHECK(listener>=0x73000000);
    ctx.r5.u64=0x1700; ctx.r6.u64=0x1704;
    core::store(0x1700,UINT64_MAX,8); __imp__XNotifyGetNext(ctx,memory.base());
    CHECK(ctx.r3.u32==0 && core::load(0x1700,8)==0);
    ctx={}; ctx.r3.u64=0x1700; ctx.r5.u64=0; ctx.r6.u64=0;
    __imp__NtCreateEvent(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    const auto event=core::load(0x1700,4);
    core::store(0x1960,0,8);
    ctx={}; ctx.r3.u64=event; ctx.r4.u64=1; ctx.r6.u64=0x1960;
    __imp__NtWaitForSingleObjectEx(ctx,memory.base()); CHECK(ctx.r3.u32==0x102);
    auto dispatcher=[&](uint32_t object,uint32_t type,uint32_t state) {
        const uint8_t header[20]{}; memory.write(object,header,sizeof(header));
        core::store(object,type,1); core::store(object+4,state,4);
        core::store(object+8,object+8,4); core::store(object+12,object+8,4);
    };
    auto wait_kernel=[&](uint32_t object,uint32_t timeout) {
        ctx={}; ctx.r3.u64=object; ctx.r4.u64=3; ctx.r5.u64=1; ctx.r7.u64=timeout;
        __imp__KeWaitForSingleObject(ctx,memory.base());
        CHECK(ctx.r4.u32==3 && ctx.r5.u32==1);
    };
    dispatcher(0x1b00,1,0); wait_kernel(0x1b00,0x1960); CHECK(ctx.r3.u32==0x102);
    dispatcher(0x1b20,0,1);
    for (unsigned i=0;i<2;++i) { wait_kernel(0x1b20,0x1960); CHECK(ctx.r3.u32==0 && core::load(0x1b24,4)==1); }
    for (uint32_t object:{0x1b00u,0x1b20u}) {
        ctx={}; ctx.r3.u64=object; __imp__KeSetEvent(ctx,memory.base());
        ctx.r3.u64=object; __imp__KeResetEvent(ctx,memory.base());
        CHECK(ctx.r3.u32==1 && core::load(object+4,4)==0);
        ctx.r3.u64=object; __imp__KeResetEvent(ctx,memory.base()); CHECK(ctx.r3.u32==0);
        wait_kernel(object,0x1960); CHECK(ctx.r3.u32==0x102);
    }
    ctx={}; ctx.r3.u64=0x1b20; __imp__KeSetEvent(ctx,memory.base());
    dispatcher(0x1b40,3,0); rejected=false;
    try { wait_kernel(0x1b40,0x1960); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected);
    dispatcher(0x1b60,5,1); core::store(0x1b70,2,4);
    wait_kernel(0x1b60,0x1960); CHECK(ctx.r3.u32==0);
    wait_kernel(0x1b60,0x1960); CHECK(ctx.r3.u32==0x102);
    core::store(0x1c00,0x1b00,4); core::store(0x1c04,0x1b20,4);
    ctx={}; ctx.r3.u64=2; ctx.r4.u64=0x1c00; ctx.r5.u64=1; ctx.r7.u64=1; ctx.r9.u64=0x1960;
    __imp__KeWaitForMultipleObjects(ctx,memory.base()); CHECK(ctx.r3.u32==1);
    ctx.r3.u64=2; ctx.r5.u64=0;
    __imp__KeWaitForMultipleObjects(ctx,memory.base()); CHECK(ctx.r3.u32==0x102);
    ctx={}; ctx.r3.u64=0x1b00; __imp__KeSetEvent(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    ctx={}; ctx.r3.u64=2; ctx.r4.u64=0x1c00; ctx.r7.u64=1; ctx.r9.u64=0x1960;
    __imp__KeWaitForMultipleObjects(ctx,memory.base()); CHECK(ctx.r3.u32==0 && core::load(0x1b04,4)==0);
    ctx.r3.u64=0; rejected=false;
    try { __imp__KeWaitForMultipleObjects(ctx,memory.base()); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected);
    PPCContext section{}; section.r3.u64=0x1d00;
    __imp__RtlInitializeCriticalSection(section,memory.base());
    __imp__RtlEnterCriticalSection(section,memory.base());
    bool wrong_owner=false;
    GuestThread signaler(memory,[&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        PPCContext foreign{}; foreign.r3.u64=0x1d00;
        try { __imp__RtlLeaveCriticalSection(foreign,memory.base()); }
        catch (const std::runtime_error&) { wrong_owner=true; }
        PPCContext signal{}; signal.r3.u64=0x1b00; __imp__KeSetEvent(signal,memory.base());
        CHECK(signal.r3.u32==0);
    });
    core::store(0x1970,uint64_t(-10000000ll),8);
    wait_kernel(0x1b00,0x1970); const auto waited=ctx.r3.u32;
    __imp__RtlLeaveCriticalSection(section,memory.base());
    signaler.join();
    CHECK(waited==0 && core::load(0x1b04,4)==0 && wrong_owner);
    core::store(0x1c00,event,4); core::store(0x1c04,listener,4);
    auto nt_multiple=[&](uint32_t type,uint32_t timeout=0x1960) {
        ctx={}; ctx.r3.u64=2; ctx.r4.u64=0x1c00; ctx.r5.u64=type; ctx.r6.u64=1; ctx.r8.u64=timeout;
        __imp__NtWaitForMultipleObjectsEx(ctx,memory.base());
    };
    nt_multiple(1); CHECK(ctx.r3.u32==0x102);
    ctx={}; ctx.r3.u64=event; __imp__NtSetEvent(ctx,memory.base());
    nt_multiple(1); CHECK(ctx.r3.u32==0);
    nt_multiple(0); CHECK(ctx.r3.u32==0x102);
    core::store(0x1970,1,8); nt_multiple(0,0x1970); CHECK(ctx.r3.u32==0x102);
    core::store(0x1c04,event,4); rejected=false;
    try { nt_multiple(1); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected);
    wait_kernel(0x1b00,0x1960); CHECK(ctx.r3.u32==0x102);
    // A timed-out WaitAll consumes none of the auto-reset done signals; a successful one consumes all.
    std::array<uint32_t,3> done{};
    for (unsigned i=0;i<3;++i) {
        ctx={}; ctx.r3.u64=0x1c20+i*4; ctx.r5.u64=1; ctx.r6.u64=i<2;
        __imp__NtCreateEvent(ctx,memory.base()); CHECK(ctx.r3.u32==0);
        done[i]=uint32_t(core::load(0x1c20+i*4,4));
    }
    auto all_done=[&] {
        ctx={}; ctx.r3.u64=3; ctx.r4.u64=0x1c20; ctx.r6.u64=1; ctx.r8.u64=0x1960;
        __imp__NtWaitForMultipleObjectsEx(ctx,memory.base());
    };
    all_done(); CHECK(ctx.r3.u32==0x102);
    ctx={}; ctx.r3.u64=done[2]; __imp__NtSetEvent(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    all_done(); CHECK(ctx.r3.u32==0);
    for (const auto handle:done) {
        ctx={}; ctx.r3.u64=handle; ctx.r4.u64=1; ctx.r6.u64=0x1960;
        __imp__NtWaitForSingleObjectEx(ctx,memory.base()); CHECK(ctx.r3.u32==0x102);
        ctx={}; ctx.r3.u64=handle; __imp__NtClose(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    }
    ctx.r3.u64=event; __imp__NtClearEvent(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    ctx={};
    core::store(0x1810,0xdeadbeef,4); core::store(0x1814,0x1820,4); core::store(0x1818,0x1824,4);
    ctx.r3.u64=0xfa; ctx.r4.u64=0x7001b; ctx.r5.u64=0x1810;
    __imp__XMsgInProcessCall(ctx,memory.base());
    CHECK(ctx.r3.u32==0 && core::load(0x1820,8)==0 && core::load(0x1810,4)==0xdeadbeef);
    core::store(0x1820,0x12345678,4); core::store(0x1818,0xfffffff0,4);
    ctx.r3.u64=0xfa; rejected=false;
    try { __imp__XMsgInProcessCall(ctx,memory.base()); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected && core::load(0x1820,4)==0x12345678);
    ctx={}; ctx.r3.u64=0xfa; ctx.r4.u64=0x7001a; ctx.r6.u64=0x1810; ctx.r7.u64=12;
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    // Only the reference backend can prove that no write occurred via page versions.
    const auto xmp_input=memory.capture_write_versions(0x1810,12);
#endif
    __imp__XMsgStartIORequestEx(ctx,memory.base());
    CHECK(ctx.r3.u32==0);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    CHECK(!memory.written_since(xmp_input));
#endif
    ctx.r3.u64=0xfa; ctx.r5.u64=0x1800; rejected=false;
    try { __imp__XMsgStartIORequestEx(ctx,memory.base()); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    CHECK(!memory.written_since(xmp_input));
#endif
    ctx={}; ctx.r3.u64=0xfb; ctx.r4.u64=0xb0006;
    __imp__XMsgStartIORequest(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    const uint8_t empty[28]{}; memory.write(0x1800,empty,sizeof(empty));
    core::store(0x180c,event,4); core::store(0x1800,0xffffffff,4);
    ctx.r3.u64=0xfb; ctx.r5.u64=0x1800;
    __imp__XMsgStartIORequest(ctx,memory.base());
    CHECK(ctx.r3.u32==997 && core::load(0x1800,8)==0 && core::load(0x1818,4)==0);
    ctx={}; ctx.r3.u64=event; __imp__NtSetEvent(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    ctx.r3.u64=event; __imp__NtClearEvent(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    ctx.r3.u64=event; __imp__NtClose(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    ctx.r3.u64=listener; __imp__NtSetEvent(ctx,memory.base()); CHECK(ctx.r3.u32==0xc0000024);
    ctx.r3.u64=listener; __imp__NtClose(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    ctx.r3.u64=listener; __imp__NtSetEvent(ctx,memory.base()); CHECK(ctx.r3.u32==0xc0000008);
    ctx={}; ctx.r3.u64=0x1700; ctx.r5.u64=0xffffffff; ctx.r6.u64=1;
    __imp__NtCreateSemaphore(ctx,memory.base()); CHECK(ctx.r3.u32==0xc000000d && core::load(0x1700,4)==0);
    ctx.r3.u64=0x1700; ctx.r5.u64=0; __imp__NtCreateSemaphore(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    ctx.r3.u64=core::load(0x1700,4); __imp__NtClose(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    ctx={}; ctx.r3.u64=1; ctx.r4.u64=0x0202; ctx.r5.u64=0x3b00;
    core::store(0x3c90,0x12345678,4); __imp__NetDll_WSAStartup(ctx,memory.base());
    CHECK(ctx.r3.u32==0 && core::load(0x3b00,2)==0x0202 && core::load(0x3c90,4)==0x12345678);
    ctx={}; ctx.r3.u64=0x1800; core::store(0x1804,0x12345678,4);
    __imp__XAudioGetSpeakerConfig(ctx,memory.base());
    CHECK(ctx.r3.u32==0 && core::load(0x1800,4)==0x10001 && core::load(0x1804,4)==0x12345678);
    ctx.r3.u64=1; ctx.r4.u64=0x1800; __imp__XAudioGetVoiceCategoryVolume(ctx,memory.base());
    CHECK(ctx.r3.u32==0 && core::load(0x1800,4)==0x3f800000 && core::load(0x1804,4)==0x12345678);
    memory.write(0x2200,"n=%d",5);
    for (uint32_t size:{3u,4u,5u}) {
        core::store(0x2300,UINT64_MAX,8);
        ctx={}; ctx.r3.u64=0x2300; ctx.r4.u64=size; ctx.r5.u64=0x2200; ctx.r6.s64=-7;
        __imp___snprintf(ctx,memory.base());
        CHECK(ctx.r3.s64==(size<4 ? -1 : 4));
        CHECK(core::load(0x2300,3)==0x6e3d2d && core::load(0x2300+size,1)==0xff);
        if (size==5) CHECK(core::load(0x2304,1)==0);
    }
    memory.write(0x2200,"%d,%d,%d,%d,%d,%d",18);
    ctx={}; ctx.r1.u64=0x7000; ctx.r3.u64=0x2300; ctx.r4.u64=20; ctx.r5.u64=0x2200;
    ctx.r6.u64=1; ctx.r7.u64=2; ctx.r8.u64=3; ctx.r9.u64=4; ctx.r10.u64=5; core::store(0x7054,6,8);
    __imp___snprintf(ctx,memory.base()); CHECK(ctx.r3.s64==11 && core::load(0x230a,2)==0x3600);
    core::store(0x7fff,0xaa,1); ctx.r3.u64=0x7fff; rejected=false;
    try { __imp___snprintf(ctx,memory.base()); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected && core::load(0x7fff,1)==0xaa);
    // vsprintf: va_list of consecutive 8-byte slots; strings, hex, width and doubles.
    memory.write(0x2200,"%s-%04X-%.2f",13); memory.write(0x2280,"gp",3);
    core::store(0x2400,0x2280,8); core::store(0x2408,0xbeef,8); core::store(0x2410,std::bit_cast<uint64_t>(1.5),8);
    ctx={}; ctx.r3.u64=0x2300; ctx.r4.u64=0x2200; ctx.r5.u64=0x2400; __imp__vsprintf(ctx,memory.base());
    CHECK(ctx.r3.s64==12 && core::load(0x2300,4)==0x67702d42 && core::load(0x2304,4)==0x4545462d && core::load(0x2308,4)==0x312e3530);
    CHECK(core::load(0x2300+12,1)==0);
    memory.write(0x2200,"%d",3); core::store(0x2400,uint64_t(-3ll),8);
    ctx={}; ctx.r3.u64=0x2300; ctx.r4.u64=0x2200; ctx.r5.u64=0x2400; __imp__vsprintf(ctx,memory.base());
    CHECK(ctx.r3.s64==2 && core::load(0x2300,3)==0x2d3300);
    core::store(0x1960,uint64_t(-10000ll),8);
    ctx={}; ctx.r3.u64=1; ctx.r5.u64=0x1960;
    const auto before_delay=core::time_base(); __imp__KeDelayExecutionThread(ctx,memory.base());
    CHECK(ctx.r3.u32==0 && core::time_base()>before_delay);
    core::store(0x1960,1,8); ctx.r3.u64=1; rejected=false;
    try { __imp__KeDelayExecutionThread(ctx,memory.base()); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected);
}
