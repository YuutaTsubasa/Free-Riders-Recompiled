// SPDX-License-Identifier: GPL-3.0-or-later
#include <Windows.h>
#include "guest_threads.h"
#include "guest_services.h"
#include "runtime.h"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
void WorkerDoneMidAsmHook();

// Exercise the real thread/wait services with the existing host-only PPC context.
namespace core {
uint64_t load(uint32_t address,unsigned width) {
    uint8_t bytes[8]{}; guest_thread->memory->read(address,bytes,width);
    uint64_t value=0; for (unsigned i=0;i<width;++i) value=(value<<8)|bytes[i]; return value;
}
void store(uint32_t address,uint64_t value,unsigned width) {
    uint8_t bytes[8]{}; for (unsigned i=0;i<width;++i) bytes[i]=uint8_t(value>>((width-i-1)*8));
    guest_thread->memory->write(address,bytes,width);
}
void zero(uint32_t address,unsigned length) { CHECK(length<=128); const uint8_t bytes[128]{}; guest_thread->memory->write(address,bytes,length); }
bool valid_function(uint32_t address) { return address==0x10000 || address==0x10004; }
void initialize_context(PPCContext& ctx) {
    ctx.fpscr.csr=ctx.fpscr.getcsr()|0x1F80;
    ctx.fpscr.setcsr(ctx.fpscr.csr);
}
void call_indirect(PPCContext& ctx,uint8_t*,uint32_t address) {
    CHECK(address==0x10000 && ctx.r3.u32==0x10004);
    if (ctx.r4.u32==1) { ctx.r3.u64=7; terminate_guest_thread(ctx); }
    if (ctx.r4.u32==2) {
        ctx.r3.u64=0xfffffffe; ctx.r4.u64=0;
        suspend_guest_thread(ctx); CHECK(ctx.r3.u32==0);
    }
    if (ctx.r4.u32==3) WorkerDoneMidAsmHook();
    ctx.r3.u64=7;
}
uint64_t guest_system_time() { return 0; }
}

struct Created { uint32_t handle,id,object,stack,argument; bool suspended; };
static size_t created_count=0;
static Created create(uint32_t stack=0x10000,uint32_t argument=0,bool suspended=true) {
    PPCContext ctx{};
    ctx.r3.u64=0x1000; ctx.r4.u64=stack; ctx.r5.u64=0x1004;
    ctx.r6.u64=0x10000; ctx.r7.u64=0x10004; ctx.r8.u64=argument; ctx.r9.u64=suspended; ctx.r13.u64=0x70000000;
    core::create_guest_thread(ctx); CHECK(ctx.r3.u32==0);
    Created result{uint32_t(core::load(0x1000,4)),uint32_t(core::load(0x1004,4)),0,stack,argument,suspended};
    ctx={}; ctx.r3.u64=result.handle; ctx.r5.u64=0x1008;
    core::reference_thread(ctx); CHECK(ctx.r3.u32==0);
    result.object=uint32_t(core::load(0x1008,4));
    ctx.r3.u64=result.object; core::dereference_thread(ctx); CHECK(ctx.r3.u32==0);
    ++created_count;
    return result;
}
static void finish(const Created& thread) {
    const auto native=core::retain_native_thread(thread.handle); CHECK(native);
    PPCContext ctx{}; ctx.r3.u64=thread.handle;
    if (thread.suspended) { core::resume_guest_thread(ctx); CHECK(ctx.r3.u32==0); }
    if (thread.argument==2) {
        const auto deadline=GetTickCount64()+5000;
        while (!core::load(thread.object+0xbc,1) && GetTickCount64()<deadline)
            CHECK(WaitForSingleObject(native.get(),1)==WAIT_TIMEOUT);
        CHECK(core::load(thread.object+0xbc,1)==1);
        ctx.r3.u64=thread.handle; core::resume_guest_thread(ctx); CHECK(ctx.r3.u32==0);
    }
    CHECK(WaitForSingleObject(native.get(),5000)==WAIT_OBJECT_0);
    DWORD status=0; CHECK(GetExitCodeThread(native.get(),&status) && status==7);
}
static void close(const Created& thread) {
    PPCContext ctx{}; ctx.r3.u64=thread.handle;
    CHECK(core::close_guest_thread(ctx) && ctx.r3.u32==0);
    CHECK(!core::retain_native_thread(thread.handle));
}
static void reference(const Created& thread) {
    PPCContext ctx{}; ctx.r3.u64=thread.handle; ctx.r5.u64=0x1008;
    core::reference_thread(ctx); CHECK(ctx.r3.u32==0 && core::load(0x1008,4)==thread.object);
}
static void dereference(const Created& thread) {
    PPCContext ctx{}; ctx.r3.u64=thread.object; core::dereference_thread(ctx); CHECK(ctx.r3.u32==0);
}
static std::vector<uint8_t> snapshot(GuestMemory& memory,const Created& thread) {
    const uint32_t slot=thread.object-0x1000;
    CHECK(core::load(slot,4)==slot+0x2000 && core::load(slot+0x30,4)==slot);
    CHECK(core::load(slot+0x70,4)==slot+0x21000+thread.stack && core::load(slot+0x74,4)==slot+0x21000);
    CHECK(core::load(thread.object+0x14c,4)==thread.id && core::load(thread.object+0xbc,1)==1);
    std::vector<uint8_t> bytes(0x21000+thread.stack);
    memory.read(slot,bytes.data(),bytes.size());
    // Creation time, identity and stack top are the only varying fresh fields in this fixture.
    for (const auto offset:std::array<uint32_t,5>{0x70,0x105c,0x10d0,0x1130,0x114c})
        std::fill_n(bytes.begin()+offset,offset==0x1130 ? 8 : 4,0);
    return bytes;
}
static void check_waits(const Created& first,const Created& second) {
    core::store(0x1020,first.handle,4); core::store(0x1024,second.handle,4);
    core::store(0x1030,0,8);
    PPCContext ctx{}; ctx.r3.u64=first.handle; ctx.r6.u64=0x1030;
    core::wait_single(ctx); CHECK(ctx.r3.u32==0);
    ctx={}; ctx.r3.u64=2; ctx.r4.u64=0x1020; ctx.r8.u64=0x1030;
    core::wait_multiple(ctx); CHECK(ctx.r3.u32==0);
    reference(first); reference(second); close(first); close(second);
    ctx={}; ctx.r3.u64=first.handle; ctx.r6.u64=0x1030;
    core::wait_single(ctx); CHECK(ctx.r3.u32==0xc0000008);
    ctx={}; ctx.r3.u64=first.object; ctx.r7.u64=0x1030;
    core::kernel_wait(ctx); CHECK(ctx.r3.u32==0);
    core::store(0x1020,first.object,4); core::store(0x1024,second.object,4);
    for (uint32_t type=0;type<2;++type) {
        ctx={}; ctx.r3.u64=2; ctx.r4.u64=0x1020; ctx.r5.u64=type; ctx.r9.u64=0x1030;
        core::kernel_wait_multiple(ctx); CHECK(ctx.r3.u32==0);
    }
    dereference(first); dereference(second);
}
static void exercise(GuestMemory& memory) {
    core::initialize_guest_threads(memory,nullptr,nullptr,0x2000,16,64,64,0x4000,[](const char*) { std::abort(); });
    const auto first=create();
    const auto fresh=snapshot(memory,first);
    finish(first); close(first);
    DWORD baseline=0; CHECK(GetProcessHandleCount(GetCurrentProcess(),&baseline));
    std::set<uint32_t> handles{first.handle}, ids{first.id};
    for (unsigned i=0;i<300;++i) {
        // Dirty PCR, object, TLS, bank and stack, preserving only the reclaim guard's suspend byte.
        std::memset(memory.base()+first.object-0x1000,0xa5,0x31000);
        core::store(first.object+0xbc,0,1);
        memory.set_protection(first.object-0x1000,0x31000,2);
        const auto thread=create(i%2 ? 0x4000 : 0x10000,i%3);
        CHECK(thread.object==first.object);
        CHECK(handles.insert(thread.handle).second && ids.insert(thread.id).second);
        const auto bytes=snapshot(memory,thread);
        CHECK(std::equal(bytes.begin(),bytes.end(),fresh.begin()));
        CHECK(std::all_of(memory.base()+first.object-0x1000+bytes.size(),
            memory.base()+first.object-0x1000+0x31000,[](uint8_t byte) { return byte==0; }));
        for (uint32_t offset=0;offset<0x31000;offset+=GuestMemory::page_size)
            CHECK(memory.protection(first.object-0x1000+offset)==4);
        PPCContext stale{}; stale.r3.u64=first.handle;
        core::resume_guest_thread(stale); CHECK(stale.r3.u32==0xc0000008);
        finish(thread); close(thread);
        DWORD count=0; CHECK(GetProcessHandleCount(GetCurrentProcess(),&count) && count<=baseline+1);
    }
    auto kept=create(); finish(kept);
    auto probe=create(); CHECK(probe.object!=kept.object); finish(probe); close(probe);
    reference(kept); close(kept);
    probe=create(); CHECK(probe.object!=kept.object); finish(probe); close(probe);
    dereference(kept);
    kept=create(); CHECK(kept.object==first.object); finish(kept);
    auto retained=core::retain_native_thread(kept.handle); close(kept);
    probe=create(); CHECK(probe.object!=kept.object); finish(probe); close(probe);
    CHECK(WaitForSingleObject(retained.get(),0)==WAIT_OBJECT_0);
    retained.reset();
    probe=create(); CHECK(probe.object==kept.object); finish(probe); close(probe);
    probe=create(0x10000,0,false); CHECK(probe.object==kept.object); finish(probe); close(probe);
    // Keep a completed, closed thread inside an actual WaitAll until its other event is signaled.
    kept=create(); finish(kept); retained=core::retain_native_thread(kept.handle);
    PPCContext event_request{}; event_request.r3.u64=0x1040;
    core::event_create(event_request); CHECK(event_request.r3.u32==0);
    const auto event=uint32_t(core::load(0x1040,4));
    core::store(0x1050,kept.handle,4); core::store(0x1054,event,4);
    core::store(0x1070,uint64_t(0)-50000000,8);
    GuestThread waiter(memory,[&] {
        PPCContext wait{}; wait.r3.u64=2; wait.r4.u64=0x1050; wait.r8.u64=0x1070;
        core::wait_multiple(wait); CHECK(wait.r3.u32==0);
    });
    const auto wait_deadline=GetTickCount64()+5000;
    while (retained.use_count()<3 && GetTickCount64()<wait_deadline) Sleep(1);
    CHECK(retained.use_count()==3);
    close(kept); retained.reset();
    probe=create(); CHECK(probe.object!=kept.object); finish(probe); close(probe);
    event_request={}; event_request.r3.u64=event; core::event_set(event_request); CHECK(event_request.r3.u32==0);
    waiter.join();
    event_request.r3.u64=event; CHECK(core::close_native_object(event_request) && event_request.r3.u32==0);
    probe=create(); CHECK(probe.object==kept.object); finish(probe); close(probe);
    // A closed suspended native thread is still live and must retain its slot.
    kept=create(); retained=core::retain_native_thread(kept.handle); close(kept);
    probe=create(); CHECK(probe.object!=kept.object); finish(probe); close(probe);
    core::store(kept.object+0xbc,0,1); CHECK(ResumeThread(retained.get())==1);
    CHECK(WaitForSingleObject(retained.get(),5000)==WAIT_OBJECT_0); retained.reset();
    kept=create(); finish(kept); probe=create(); finish(probe); check_waits(kept,probe);
    // Early failure after retaining the first wait handle must release that pin.
    kept=create(); finish(kept);
    core::store(0x1020,kept.handle,4); core::store(0x1024,0,4);
    PPCContext ctx{}; ctx.r3.u64=2; ctx.r4.u64=0x1020;
    core::wait_multiple(ctx); CHECK(ctx.r3.u32==0xc0000008); close(kept);
    probe=create(); CHECK(probe.object==kept.object); finish(probe); close(probe);
    std::vector<Created> full;
    for (unsigned i=0;i<96;++i) full.push_back(create());
    bool rejected=false;
    try { (void)create(); } catch (const std::runtime_error& error) {
        rejected=std::string(error.what())=="guest thread slot capacity exhausted live=96 finished=0 closed=0";
    }
    CHECK(rejected);
    finish(full[0]); close(full[0]);
    const auto replacement=create(); CHECK(replacement.object==full[0].object && replacement.handle!=full[0].handle);
    finish(replacement); close(replacement);
    for (unsigned i=1;i<full.size();++i) { finish(full[i]); close(full[i]); }
    kept=create(); finish(kept); close(kept);
    core::store(kept.object+0xbc,1,1);
    probe=create(); CHECK(probe.object!=kept.object); finish(probe); close(probe);
    core::store(kept.object+0xbc,0,1);
    kept=create(0x10000,3); finish(kept); close(kept);
    probe=create(); CHECK(probe.object!=kept.object); finish(probe); close(probe);
    // CPU diagnostics keep every historical sample after their native handles are released.
    CHECK(core::report_guest_threads()==created_count+2);
}
int main() try {
    GuestMemory memory; memory.commit(0x1000,0x2000); memory.commit(0x70000000,0x2000);
    const std::array<uint8_t,16> tls={1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16};
    memory.write(0x2000,tls.data(),tls.size());
    GuestThread caller(memory,[&] {
        guest_thread->thread_object=0x70001000;
        exercise(memory);
    });
    caller.join();
    std::puts("guest thread slot reuse passed");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr,"guest thread slots: %s\n",error.what()); return 1;
}
