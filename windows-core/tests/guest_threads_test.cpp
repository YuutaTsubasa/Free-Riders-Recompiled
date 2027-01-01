// SPDX-License-Identifier: GPL-3.0-or-later
#include "guest_threads.h"
#include "runtime.h"
#include "host_scheduler.h"
#include "graphics_backend.h"
#include <Windows.h>
#include <cstdlib>
#include <array>
#include <bit>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
void WorkerDoneMidAsmHook();
void HelperDoneMidAsmHook();
static void (*done_hook)()=WorkerDoneMidAsmHook;
static std::atomic<bool> late_ready=false, late_release=false;
static void self_suspend(PPCContext& ctx) {
    ctx.r3.u64=0xfffffffe; ctx.r4.u64=0x1934;
    __imp__NtSuspendThread(ctx,guest_thread->memory->base());
    CHECK(ctx.r3.u32==0 && core::load(0x1934,4)==0);
}
static void late_self_suspend(PPCContext& ctx) {
    done_hook();
    late_ready=true;
    while (!late_release) Sleep(1);
    ctx.r3.u64=0xfffffffe; ctx.r4.u64=0x1944;
    __imp__NtSuspendThread(ctx,guest_thread->memory->base());
    CHECK(ctx.r3.u32==0 && core::load(0x1944,4)==0);
    if (done_hook==WorkerDoneMidAsmHook || core::scheduler_options().wake_credit) self_suspend(ctx);
}
static void unarmed_self_suspend(PPCContext& ctx) {
    late_ready=true;
    while (!late_release) Sleep(1);
    self_suspend(ctx);
}
void test_guest_threads(GuestMemory& memory) {
    GROUP_AFFINITY original_affinity{};
    CHECK(GetThreadGroupAffinity(GetCurrentThread(),&original_affinity));
    PROCESSOR_NUMBER original_ideal{};
    CHECK(GetThreadIdealProcessorEx(GetCurrentThread(),&original_ideal));
    std::array<uintptr_t,12> processors{};
    for (uint32_t cpu=0;cpu<processors.size();++cpu) processors[cpu]=core::host_processor_mask(cpu);
    auto renderer=core::make_graphics_backend();
    if (renderer->renders()) renderer->create(1280,720);
    GROUP_AFFINITY live_affinity{};
    CHECK(GetThreadGroupAffinity(GetCurrentThread(),&live_affinity));
    PROCESSOR_NUMBER live_ideal{};
    CHECK(GetThreadIdealProcessorEx(GetCurrentThread(),&live_ideal));
    CHECK(live_affinity.Mask==original_affinity.Mask && live_affinity.Group==original_affinity.Group);
    CHECK(live_ideal.Group==original_ideal.Group && live_ideal.Number==original_ideal.Number);
    for (uint32_t cpu=0;cpu<processors.size();++cpu) CHECK(core::host_processor_mask(cpu)==processors[cpu]);
    core::initialize_guest_threads(memory,nullptr,nullptr,0,0,64,64,0x4000,[](const char*) { std::abort(); });
    if (core::scheduler_options().priorities) {
        CHECK(GetThreadPriority(GetCurrentThread())==THREAD_PRIORITY_HIGHEST);
    }
    for (unsigned i=0;i<2;++i) {
        PPCContext ctx{}; ctx.r13.u64=0x70000000;
        ctx.r3.u64=0x1900; ctx.r5.u64=0x1904; ctx.r6.u64=0x824B11A0; ctx.r7.u64=0x824B11A0; ctx.r9.u64=1;
        __imp__ExCreateThread(ctx,memory.base()); CHECK(ctx.r3.u32==0);
        const auto handle=uint32_t(core::load(0x1900,4));
        CHECK(core::load(0x1904,4)==i+2);
        auto native=core::guest_native_thread(handle); CHECK(native);
        GROUP_AFFINITY initial_affinity{}; CHECK(GetThreadGroupAffinity(native,&initial_affinity));
        DWORD_PTR process_allowed=0, process_system=0;
        CHECK(GetProcessAffinityMask(GetCurrentProcess(),&process_allowed,&process_system));
        CHECK(core::scheduler_options().soft_affinity ? initial_affinity.Mask==process_allowed : std::has_single_bit(initial_affinity.Mask));
        if (core::scheduler_options().soft_affinity) {
            PROCESSOR_NUMBER ideal{}; CHECK(GetThreadIdealProcessorEx(native,&ideal));
            CHECK((uintptr_t(1)<<ideal.Number)==core::host_processor_mask(uint32_t(core::load(ctx.r13.u32+0x10c,1))));
        }
        if (core::scheduler_options().priorities) {
            BOOL disabled=FALSE;
            CHECK(GetThreadPriorityBoost(native,&disabled) && disabled);
        }
        CHECK(WaitForSingleObject(native,0)==WAIT_TIMEOUT);
        ctx.r3.u64=handle; ctx.r4.u64=0x72300000; ctx.r5.u64=0x1908;
        __imp__ObReferenceObjectByHandle(ctx,memory.base()); CHECK(ctx.r3.u32==0);
        const auto object=uint32_t(core::load(0x1908,4));
        CHECK(core::load(object,1)==6 && core::load(object+0xbc,1)==1);
        CHECK(core::load(object+0x14c,4)==i+2 && core::load(object+0x150,4)==0x824B11A0);
        ctx.r3.u64=handle; ctx.r4.u64=0x190c;
        __imp__NtSuspendThread(ctx,memory.base());
        CHECK(ctx.r3.u32==0 && core::load(0x190c,4)==1 && core::load(object+0xbc,1)==2);
        ctx.r3.u64=handle; __imp__NtResumeThread(ctx,memory.base());
        CHECK(ctx.r3.u32==0 && core::load(0x190c,4)==2 && core::load(object+0xbc,1)==1);
        CHECK(WaitForSingleObject(native,0)==WAIT_TIMEOUT);
        ctx.r3.u64=object; ctx.r4.u64=0;
        __imp__KeSetBasePriorityThread(ctx,memory.base()); CHECK(ctx.r3.s32==0);
        ctx.r3.u64=object; ctx.r4.s64=-35;
        __imp__KeSetBasePriorityThread(ctx,memory.base()); CHECK(ctx.r3.s32==0);
        ctx.r3.u64=object; __imp__KeQueryBasePriorityThread(ctx,memory.base()); CHECK(ctx.r3.s64==-2);
        ctx.r3.u64=object; ctx.r4.u64=0; __imp__KeSetBasePriorityThread(ctx,memory.base()); CHECK(ctx.r3.s64==-2);
        ctx.r3.u64=object; ctx.r4.s64=35; __imp__KeSetBasePriorityThread(ctx,memory.base()); CHECK(ctx.r3.s64==0);
        CHECK(GetThreadPriority(native)==core::worker_host_priority(35));
        ctx.r3.u64=object; __imp__KeQueryBasePriorityThread(ctx,memory.base()); CHECK(ctx.r3.s64==2);
        ctx.r3.u64=object; ctx.r4.u64=0; __imp__KeSetBasePriorityThread(ctx,memory.base()); CHECK(ctx.r3.s64==2);
        ctx.r3.u64=object; __imp__ObDereferenceObject(ctx,memory.base()); CHECK(ctx.r3.u32==0);
        ctx.r3.u64=object; ctx.r4.u64=2; ctx.r5.u64=0x1914;
        __imp__KeSetAffinityThread(ctx,memory.base());
        CHECK(ctx.r3.u32==0 && core::load(0x1914,4)==1 && core::load(object+0xbf,1)==1);
        CHECK(core::load(object-0x1000+0x10c,1)==1);
        GROUP_AFFINITY affinity{}; CHECK(GetThreadGroupAffinity(native,&affinity));
        DWORD_PTR allowed=0, system=0; CHECK(GetProcessAffinityMask(GetCurrentProcess(),&allowed,&system));
        CHECK(core::scheduler_options().soft_affinity ? affinity.Mask==allowed : std::has_single_bit(affinity.Mask));
        if (core::scheduler_options().soft_affinity) {
            PROCESSOR_NUMBER ideal{}; CHECK(GetThreadIdealProcessorEx(native,&ideal));
            CHECK((uintptr_t(1)<<ideal.Number)==core::host_processor_mask(1));
        }
        ctx.r3.u64=handle; ctx.r4.u64=0x1910;
        __imp__NtResumeThread(ctx,memory.base()); CHECK(ctx.r3.u32==0 && core::load(0x1910,4)==1);
        CHECK(WaitForSingleObject(native,5000)==WAIT_OBJECT_0);
        core::store(0x1920,handle,4); core::store(0x1928,0,8);
        ctx={}; ctx.r3.u64=1; ctx.r4.u64=0x1920; ctx.r6.u64=1; ctx.r8.u64=0x1928;
        __imp__NtWaitForMultipleObjectsEx(ctx,memory.base()); CHECK(ctx.r3.u32==0);
        CHECK(core::load(object+0xbc,1)==0);
        ctx.r3.u64=handle; __imp__NtClose(ctx,memory.base()); CHECK(ctx.r3.u32==0);
        ctx.r3.u64=handle; ctx.r4.u64=0; __imp__NtResumeThread(ctx,memory.base()); CHECK(ctx.r3.u32==0xc0000008);
    }
    PPCContext ctx{}; ctx.r13.u64=0x70000000;
    ctx.r3.u64=0x70001000; ctx.r4.u64=16; __imp__KeSetBasePriorityThread(ctx,memory.base()); CHECK(ctx.r3.s64==0);
    ctx.r3.u64=0x70001000; __imp__KeQueryBasePriorityThread(ctx,memory.base()); CHECK(ctx.r3.s64==16);
    ctx.r3.u64=0x70001000; ctx.r4.u64=0; __imp__KeSetBasePriorityThread(ctx,memory.base()); CHECK(ctx.r3.s64==16);
    ctx.r1.u64=0x7000;
    const auto sleeper=core::start_guest_system_thread(ctx,self_suspend);
    auto native=core::guest_native_thread(sleeper);
    ctx={}; ctx.r3.u64=sleeper; ctx.r4.u64=0x72300000; ctx.r5.u64=0x1938;
    __imp__ObReferenceObjectByHandle(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    const auto object=uint32_t(core::load(0x1938,4)),count_address=object+0xbc;
    const auto deadline=GetTickCount64()+5000;
    while (!core::load(count_address,1) && GetTickCount64()<deadline)
        CHECK(WaitForSingleObject(native,1)==WAIT_TIMEOUT);
    CHECK(core::load(count_address,1)==1);
    ctx={}; ctx.r3.u64=sleeper; ctx.r4.u64=0x1930;
    __imp__NtSuspendThread(ctx,memory.base()); CHECK(ctx.r3.u32==0 && core::load(0x1930,4)==1);
    ctx.r3.u64=sleeper; __imp__NtResumeThread(ctx,memory.base());
    CHECK(ctx.r3.u32==0 && core::load(0x1930,4)==2 && WaitForSingleObject(native,0)==WAIT_TIMEOUT);
    ctx.r3.u64=sleeper; __imp__NtResumeThread(ctx,memory.base());
    CHECK(ctx.r3.u32==0 && core::load(0x1930,4)==1 && WaitForSingleObject(native,5000)==WAIT_OBJECT_0);
    CHECK(core::load(count_address,1)==0);
    for (const auto hook:std::array<void(*)(),4>{WorkerDoneMidAsmHook,RaceWorkerDoneMidAsmHook,HelperDoneMidAsmHook,nullptr}) {
        done_hook=hook;
        const auto body=hook ? late_self_suspend : unarmed_self_suspend;
        late_ready=false; late_release=false;
        ctx={}; ctx.r13.u64=0x70000000; ctx.r1.u64=0x7000;
        const auto late=core::start_guest_system_thread(ctx,body);
        const auto late_native=core::guest_native_thread(late);
        const auto ready_deadline=GetTickCount64()+5000;
        while (!late_ready && GetTickCount64()<ready_deadline)
            CHECK(WaitForSingleObject(late_native,1)==WAIT_TIMEOUT);
        CHECK(late_ready);
        ctx={}; ctx.r3.u64=late; ctx.r4.u64=0x72300000; ctx.r5.u64=0x194c;
        __imp__ObReferenceObjectByHandle(ctx,memory.base()); CHECK(ctx.r3.u32==0);
        const auto late_object=uint32_t(core::load(0x194c,4));
        ctx={}; ctx.r3.u64=late; ctx.r4.u64=0x1948;
        __imp__NtResumeThread(ctx,memory.base()); CHECK(ctx.r3.u32==0 && core::load(0x1948,4)==0);
        late_release=true;
        // Armed credit skips exactly one suspension; an unarmed resume skips none.
        const auto suspend_deadline=GetTickCount64()+5000;
        while (!core::load(late_object+0xbc,1) && GetTickCount64()<suspend_deadline)
            CHECK(WaitForSingleObject(late_native,1)==WAIT_TIMEOUT);
        CHECK(core::load(late_object+0xbc,1)==1 && WaitForSingleObject(late_native,0)==WAIT_TIMEOUT);
        ctx={}; ctx.r3.u64=late; ctx.r4.u64=0x1948;
        __imp__NtResumeThread(ctx,memory.base()); CHECK(ctx.r3.u32==0 && core::load(0x1948,4)==1);
        CHECK(WaitForSingleObject(late_native,5000)==WAIT_OBJECT_0);
        CHECK(core::load(late_object+0xbc,1)==0);
        ctx.r3.u64=late_object; __imp__ObDereferenceObject(ctx,memory.base()); CHECK(ctx.r3.u32==0);
        ctx.r3.u64=late; __imp__NtClose(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    }
    ctx={}; ctx.r13.u64=0x70000000;
    ctx.r3.u64=0x1900; ctx.r6.u64=0; ctx.r7.u64=0x824B11A0;
    bool rejected=false;
    try { __imp__ExCreateThread(ctx,memory.base()); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected);
}
