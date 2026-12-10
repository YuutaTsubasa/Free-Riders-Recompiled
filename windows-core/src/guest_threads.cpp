// SPDX-License-Identifier: GPL-3.0-or-later
// Guest PCR/thread/TLS layouts and creation ABI from upstream fcf9b77
// guest_threads.cpp and diagnostic_main.cpp (GPL-3.0-or-later).
#include "guest_threads.h"
#include "runtime.h"
#include "diagnostics.h"
#include "host_scheduler.h"
#include "worker_completion.h"
#include "guest_services.h"
#include <chrono>
#include <Windows.h>
#include <algorithm>
#include <bit>
#include <cstdio>
#include <limits>
#include <condition_variable>
#include <array>
#include <string>
#include <string_view>

namespace core {
struct ThreadExit { uint32_t status; };
struct ThreadRecord {
    HANDLE native=nullptr;
    HANDLE self_wake=nullptr;
    uint32_t handle=0, id=0, pcr=0, object=0, tls=0, bank=0, limit=0, top=0;
    uint32_t startup=0, worker=0, argument=0, references=0;
    void (*system_body)(PPCContext&)=nullptr;
    bool open=true;
    bool self_waiting=false;
    // Only verified worker handoffs or registered pending cycles retain an early resume.
    bool wake_armed=false;
    bool wake_credit=false;
    WorkerCompletion completion;
    int guest_priority=0;
    ~ThreadRecord() {
        if (self_wake) CloseHandle(self_wake);
        if (native) CloseHandle(native);
    }
};
struct ThreadRuntime {
    GuestMemory& memory;
    GuestDevice* device;
    GuestFiles* files;
    uint32_t raw, raw_size, data_size, slots, default_stack;
    void (*fatal)(const char*);
    int32_t entry_priority=0;
    HANDLE entry_native=nullptr;
    std::mutex mutex;
    std::condition_variable completed;
    uint64_t next_dispatch=0;
    uint64_t slot_reuses=0;
    uint32_t next_id=2;
    std::vector<std::shared_ptr<ThreadRecord>> records;
};
// Runtime is process-wide; records remain until no guest or host user can reference them.
static ThreadRuntime* threads=nullptr;
static thread_local ThreadRecord* current_worker=nullptr;
#ifdef CORE_IMPORT_METRICS
// Dumped only on timeout/fault/exit; all writes are under ThreadRuntime::mutex.
struct WorkerTraceEntry { int64_t us; uint64_t generation, cycle; uint32_t op, id, worker, handle, count, flags, by, lr; };
struct WorkerTraceRing {
    char magic[16]={'S','F','R','_','W','O','R','K','E','R','_','R','I','N','G','2'};
    uint64_t next=0;
    WorkerTraceEntry entries[1024]{};
};
static WorkerTraceRing worker_ring;
static void worker_trace(uint32_t op, const ThreadRecord& record, uint32_t count, uint32_t lr, uint64_t generation=UINT64_MAX) {
    if (record.worker!=0x824C39C8 && record.worker!=0x8249EF00 && record.worker!=0x823B60C0) return;
    static const auto start=std::chrono::steady_clock::now();
    const auto us=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-start).count();
    const uint32_t by=guest_thread ? guest_thread->thread_object : 0;
    // 1 resume, 2 arm, 3 suspend, 4 wake, 5 dispatch, 6 wait begin, 7 wait end, 8 signal, 9 barrier end, 10 cycle.
    const auto handle=record.argument ? uint32_t(load(record.argument+4,4)) : 0;
    worker_ring.entries[worker_ring.next++%1024]={us,generation==UINT64_MAX ? record.completion.dispatched : generation,record.completion.running,op,
        record.id,record.worker,handle,count,
        uint32_t(record.wake_armed)|uint32_t(record.wake_credit)<<1|uint32_t(record.self_waiting)<<2,by,lr};
}
static uint64_t race_timeouts=0, helper_timeouts=0;
#else
static void worker_trace(uint32_t, const ThreadRecord&, uint32_t, uint32_t, uint64_t=UINT64_MAX) {}
#endif
void initialize_guest_threads(GuestMemory& memory, GuestDevice* device, GuestFiles* files,
        uint32_t raw, uint32_t raw_size, uint32_t data_size, uint32_t slots,
        uint32_t default_stack, void (*fatal)(const char*)) {
    if (threads || !fatal || !slots || slots>2048 || raw_size>data_size || data_size>65536 ||
        !default_stack || default_stack>0x100000 || !memory.is_committed(raw,raw_size))
        throw std::runtime_error("invalid guest thread template");
    initialize_host_scheduler();
    threads=new ThreadRuntime{memory,device,files,raw,raw_size,data_size,slots,default_stack,fatal};
    if (!DuplicateHandle(GetCurrentProcess(),GetCurrentThread(),GetCurrentProcess(),&threads->entry_native,0,FALSE,DUPLICATE_SAME_ACCESS))
        throw std::runtime_error("cannot retain entry scheduling handle");
    if (scheduler_options().priorities &&
        (!SetThreadPriority(threads->entry_native,THREAD_PRIORITY_HIGHEST) || !SetThreadPriorityBoost(threads->entry_native,TRUE)))
        throw std::runtime_error("cannot set entry scheduling priority");
    threads->records.reserve(96);
    memory.commit(0x72300000,0x1000);
}
static ThreadRuntime& runtime() {
    if (!threads) throw std::runtime_error("guest thread runtime is not initialized");
    return *threads;
}
[[noreturn]] void fail_native_worker(const char* reason) {
    runtime().fatal(reason);
    std::abort();
}
static void prefer_processor(HANDLE native,uint32_t cpu) {
    const auto mask=host_processor_mask(cpu);
    if (scheduler_options().soft_affinity) {
        if (SetThreadIdealProcessor(native,DWORD(std::countr_zero(mask)))==DWORD(-1))
            throw std::runtime_error("native ideal processor failed");
    } else if (!SetThreadAffinityMask(native,mask)) throw std::runtime_error("native thread affinity failed");
}
static void checked(uint32_t address, uint32_t bytes) {
    if (!address || !guest_thread->memory->is_committed(address,bytes)) throw std::runtime_error("invalid guest thread buffer");
}
static ThreadRecord* find_thread(uint32_t handle) {
    for (const auto& record:runtime().records) if (record->open && record->handle==handle) return record.get();
    return nullptr;
}
bool guest_workers_created() {
    if (!threads) return false;
    std::lock_guard lock(threads->mutex);
    return !threads->records.empty();
}
void* guest_native_thread(uint32_t handle) {
    std::lock_guard lock(runtime().mutex);
    auto* record=find_thread(handle); return record ? record->native : nullptr;
}
std::shared_ptr<void> retain_native_thread(uint32_t value, bool object) {
    if (!threads) return {};
    std::lock_guard lock(threads->mutex);
    for (const auto& record:threads->records)
        if (object ? record->object==value : record->open && record->handle==value)
            return std::shared_ptr<void>(record,record->native);
    return {};
}
bool close_guest_thread(PPCContext& ctx) {
    if (ctx.r3.u32<0x72200000 || ctx.r3.u32>=0x72300000) return false;
    std::lock_guard lock(runtime().mutex);
    auto* record=find_thread(ctx.r3.u32);
    if (record) record->open=false;
    ctx.r3.u64=record ? 0 : 0xc0000008;
    return true;
}
static DWORD WINAPI entry(void* opaque) {
    auto& record=*static_cast<ThreadRecord*>(opaque);
    current_worker=&record;
    auto& owner=runtime();
    GuestThreadState state{};
    state.memory=&owner.memory; state.device=owner.device; state.files=owner.files;
    state.thread_object=record.object; state.tls_bank=record.bank;
    guest_thread=&state;
    try {
        // The original publishes a job after resume; preserve the reference's startup calibration.
        Sleep(2);
        PPCContext ctx{}; initialize_context(ctx);
        ctx.r1.u64=record.top-0x100; ctx.r13.u64=record.pcr;
        if (record.system_body) { record.system_body(ctx); ctx.r3.u64=0; }
        else {
            ctx.r3.u64=record.worker; ctx.r4.u64=record.argument;
            call_indirect(ctx,owner.memory.base(),record.startup);
        }
        guest_thread=nullptr;
        return ctx.r3.u32;
    } catch (const ThreadExit& exit) {
        guest_thread=nullptr;
        return exit.status;
    } catch (const std::exception& error) {
        diagnostic_log("BOOT worker-stop id=%u pc=0x%08X last_import=%s reason=%s\n",
            record.id,state.pc,state.last_import,error.what());
        owner.fatal(error.what());
    } catch (...) { owner.fatal("unknown guest worker exception"); }
    std::terminate();
}
static void create_thread(PPCContext& ctx, void (*system_body)(PPCContext&)) {
    auto& owner=runtime();
    const uint32_t output=ctx.r3.u32, stack=ctx.r4.u32, id_output=ctx.r5.u32;
    const uint32_t startup=ctx.r6.u32, worker=ctx.r7.u32, argument=ctx.r8.u32, flags=ctx.r9.u32;
    if (output%4 || id_output%4 || (id_output && id_output==output)) throw std::runtime_error("invalid thread outputs");
    checked(output,4); if (id_output) checked(id_output,4);
    const uint32_t affinity=flags>>24;
    if ((flags&0xffffff)>1 || (affinity && ((affinity&~0x3fu) || !std::has_single_bit(affinity))) ||
        (!system_body && (!valid_function(startup) || !valid_function(worker))) ||
        (system_body && (startup || worker))) throw std::runtime_error("unsupported thread flags/entry");
    checked(ctx.r13.u32,0x2d8);
    const uint32_t cpu=affinity ? std::countr_zero(affinity) : uint32_t(load(ctx.r13.u32+0x10c,1));
    if (cpu>=6) throw std::runtime_error("invalid guest processor identity");
    const uint64_t size=std::max<uint64_t>(0x4000,(uint64_t(stack ? stack : owner.default_stack)+0xfff)&~0xfffull);
    if (size>0x100000) throw std::runtime_error("guest stack exceeds thread slot");
    std::unique_lock lock(owner.mutex);
    uint32_t index=uint32_t(owner.records.size()), old_id=0, live=0, finished=0, closed=0;
    for (uint32_t i=0;i<owner.records.size();++i) {
        const auto& candidate=owner.records[i];
        const auto status=WaitForSingleObject(candidate->native,0);
        if (status!=WAIT_OBJECT_0 && status!=WAIT_TIMEOUT) throw std::runtime_error("native guest thread exit observation failed");
        status==WAIT_OBJECT_0 ? ++finished : ++live;
        if (!candidate->open) ++closed;
        if (index==owner.records.size() && status==WAIT_OBJECT_0 && !candidate->open &&
            !candidate->references && candidate.use_count()==1 && !candidate->self_waiting &&
            !candidate->wake_armed && !candidate->wake_credit && !load(candidate->object+0xbc,1) &&
            !candidate->completion.needs_cycle() && candidate->completion.finished(candidate->completion.dispatched) &&
            candidate->completion.finished(candidate->completion.signaling)) index=i;
    }
    if (index>=96) {
        const auto reason="guest thread slot capacity exhausted live="+std::to_string(live)+
            " finished="+std::to_string(finished)+" closed="+std::to_string(closed);
        diagnostic_log("BOOT %s\n",reason.c_str());
        throw std::runtime_error(reason);
    }
    if (owner.next_id>0x40000) throw std::runtime_error("guest thread identity capacity exhausted");
    auto record=std::make_shared<ThreadRecord>();
    const uint32_t slot=0x73000000+index*0x200000;
    record->id=owner.next_id++; record->handle=0x72200000+(record->id-1)*4;
    record->pcr=slot; record->object=slot+0x1000; record->tls=slot+0x2000;
    record->bank=record->tls+owner.data_size; record->limit=slot+0x21000; record->top=record->limit+uint32_t(size);
    record->startup=startup; record->worker=worker; record->argument=argument;
    record->system_body=system_body;
    auto& memory=owner.memory;
    memory.commit(slot,0x21000+size);
    if (index<owner.records.size()) {
        const auto& previous=owner.records[index];
        old_id=previous->id;
        // Recommit preserves old bytes, including a formerly larger stack's tail.
        const auto bytes=std::max(record->top,previous->top)-slot;
        memory.set_protection(slot,bytes,4);
        std::memset(memory.base()+slot,0,bytes);
        release_guest_thread_handle(previous->native);
    }
    if (owner.raw_size) memory.write(record->tls,memory.base()+owner.raw,owner.raw_size);
    const uint32_t p=record->pcr, k=record->object;
    store(p,record->tls,4); store(p+0x30,p,4); store(p+0x70,record->top,4); store(p+0x74,record->limit,4);
    store(p+0x100,k,4); store(p+0x10c,cpu,1);
    store(k,6,1); store(k+0xbc,1,1); store(k+0xbf,cpu,1);
    store(k+0x10,k+0x10,4); store(k+0x14,k+0x10,4);
    store(k+0x40,k+0x20,4); store(k+0x44,k+0x20,4); store(k+0x48,k,4); store(k+0x4c,k+0x18,4);
    store(k+0x54,0x102,2); store(k+0x56,1,2); store(k+0x5c,record->top,4); store(k+0x60,record->limit,4);
    store(k+0x68,record->tls,4);
    store(k+0x74,k+0x74,4); store(k+0x78,k+0x74,4); store(k+0x7c,k+0x7c,4); store(k+0x80,k+0x7c,4);
    store(k+0x8b,1,1); store(k+0x9c,0xfdffd7ff,4); store(k+0xd0,record->top,4);
    FILETIME time{}; GetSystemTimeAsFileTime(&time); store(k+0x130,(uint64_t(time.dwHighDateTime)<<32)|time.dwLowDateTime,8);
    store(k+0x144,k+0x144,4); store(k+0x148,k+0x144,4); store(k+0x14c,record->id,4); store(k+0x150,worker,4);
    store(k+0x154,k+0x154,4); store(k+0x158,k+0x154,4); store(k+0x16c,flags,4); store(k+0x17c,1,4);
    DWORD native_id=0;
    record->native=CreateThread(nullptr,0,entry,record.get(),CREATE_SUSPENDED,&native_id);
    if (!record->native) throw std::runtime_error("native guest thread creation failed");
    try {
        prefer_processor(record->native,cpu);
        if (scheduler_options().priorities && !SetThreadPriorityBoost(record->native,TRUE))
            throw std::runtime_error("cannot disable worker priority boosts");
        retain_guest_thread_handle(record->native);
    }
    catch (...) {
        if (!TerminateThread(record->native,2) || WaitForSingleObject(record->native,INFINITE)!=WAIT_OBJECT_0) {
            lock.unlock();
            fail_native_worker("cannot stop failed guest thread creation");
        }
        throw;
    }
    const auto handle=record->handle, id=record->id;
    if (old_id) {
        owner.records[index]=std::move(record);
        diagnostic_log("BOOT thread-slot-reuse index=%u old_id=%u new_id=%u count=%llu\n",index,old_id,id,++owner.slot_reuses);
    } else owner.records.push_back(std::move(record));
    store(output,handle,4); if (id_output) store(id_output,id,4);
    diagnostic_log("BOOT thread-create id=%u tid=%lu handle=0x%08X startup=0x%08X worker=0x%08X argument=0x%08X flags=0x%08X\n",
        id,native_id,handle,startup,worker,argument,flags);
    ctx.r3.u64=0;
    if (!(flags&1)) {
        auto& created=*owner.records[index]; store(created.object+0xbc,0,1);
        if (ResumeThread(created.native)==DWORD(-1)) throw std::runtime_error("native guest thread resume failed");
    }
}
void create_guest_thread(PPCContext& ctx) { create_thread(ctx,nullptr); }
uint32_t start_guest_system_thread(PPCContext& caller, void (*body)(PPCContext&)) {
    if (!body || caller.r1.u32<0x100) throw std::runtime_error("invalid guest system thread request");
    const uint32_t output=caller.r1.u32-0x100;
    PPCContext request{};
    request.r3.u64=output; request.r4.u64=0x10000; request.r9.u64=1; request.r13.u64=caller.r13.u32;
    create_thread(request,body);
    const auto handle=uint32_t(load(output,4));
    request={}; request.r3.u64=handle; resume_guest_thread(request);
    if (request.r3.u32) throw std::runtime_error("guest system thread resume failed");
    return handle;
}
void resume_guest_thread(PPCContext& ctx) {
    auto& owner=runtime();
    if (guest_thread->reservation.valid) throw std::runtime_error("resume during a live guest reservation");
    if (ctx.r4.u32) { if (ctx.r4.u32%4) throw std::runtime_error("unaligned resume output"); checked(ctx.r4.u32,4); }
    std::lock_guard lock(owner.mutex);
    auto* record=find_thread(ctx.r3.u32);
    if (!record) { ctx.r3.u64=0xc0000008; return; }
    if (ctx.r4.u32 && ctx.r4.u32<=record->object+0xbc && uint64_t(ctx.r4.u32)+4>record->object+0xbc)
        throw std::runtime_error("resume output overlaps suspend count");
    const uint32_t count=uint32_t(load(record->object+0xbc,1));
    worker_trace(1,*record,count,uint32_t(ctx.lr));
    if (ctx.r4.u32) store(ctx.r4.u32,count,4);
    if (count) {
        store(record->object+0xbc,count-1,1);
        if (record->self_waiting && count==1) {
            record->self_waiting=false;
            if (!SetEvent(record->self_wake)) throw std::runtime_error("guest self-resume signal failed");
        } else {
            const DWORD previous=ResumeThread(record->native);
            if (previous==DWORD(-1) || previous!=count-uint32_t(record->self_waiting))
                throw std::runtime_error("native guest thread resume count differs");
        }
    } else if (record->object!=guest_thread->thread_object && (record->wake_armed ||
        ((record->worker==0x8249EF00 || record->worker==0x823B60C0) && scheduler_options().wake_credit &&
         record->completion.needs_cycle()))) {
        // Startup can still be finishing an idle cycle when its first dispatch resumes it.
        record->wake_credit=true;
    }
    ctx.r3.u64=0;
}
void suspend_guest_thread(PPCContext& ctx) {
    auto& owner=runtime();
    if (guest_thread->reservation.valid) throw std::runtime_error("suspend during a live guest reservation");
    const uint32_t output=ctx.r4.u32;
    if (output) { if (output%4) throw std::runtime_error("unaligned suspend output"); checked(output,4); }
    std::unique_lock lock(owner.mutex);
    ThreadRecord* record=nullptr;
    if (ctx.r3.u32==0xfffffffe) {
        for (const auto& item:owner.records) if (item->object==guest_thread->thread_object) record=item.get();
    } else record=find_thread(ctx.r3.u32);
    if (!record) { ctx.r3.u64=0xc0000008; return; }
    const uint32_t address=record->object+0xbc,count=uint32_t(load(address,1));
    if (output && output<=address && uint64_t(output)+4>address) throw std::runtime_error("suspend output overlaps suspend count");
    if (count>=0x7f) { ctx.r3.u64=0xc000004a; return; }
    if (record->object==guest_thread->thread_object) {
        worker_trace(3,*record,count,uint32_t(ctx.lr));
        if (record->self_waiting) throw std::runtime_error("duplicate self-suspend wait");
        record->wake_armed=false;
        if (record->wake_credit) {
            record->wake_credit=false;
            if (output) store(output,count,4);
            ctx.r3.u64=0; return;
        }
        if (!record->self_wake) record->self_wake=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        else if (!ResetEvent(record->self_wake)) throw std::runtime_error("guest self-suspend reset failed");
        if (!record->self_wake) throw std::runtime_error("guest self-suspend event creation failed");
        if (output) store(output,count,4);
        store(address,count+1,1); record->self_waiting=true;
        const auto wake=record->self_wake;
        lock.unlock();
        if (WaitForSingleObject(wake,INFINITE)!=WAIT_OBJECT_0) throw std::runtime_error("guest self-suspend wait failed");
#ifdef CORE_IMPORT_METRICS
        { std::lock_guard relock(owner.mutex); worker_trace(4,*record,uint32_t(load(address,1)),uint32_t(ctx.lr)); }
#endif
        ctx.r3.u64=0; return;
    }
    // Publish guest outputs before freezing a target that could own a store stripe.
    if (output) store(output,count,4);
    store(address,count+1,1);
    const DWORD previous=SuspendThread(record->native);
    if (previous==DWORD(-1) || previous!=count-uint32_t(record->self_waiting)) {
        if (previous!=DWORD(-1)) ResumeThread(record->native);
        store(address,count,1);
        throw std::runtime_error("native guest thread suspend count differs");
    }
    ctx.r3.u64=0;
}
void reference_thread(PPCContext& ctx) {
    const uint32_t handle=ctx.r3.u32, type=ctx.r4.u32, output=ctx.r5.u32;
    if (output) { if (output%4) throw std::runtime_error("unaligned thread reference output"); checked(output,4); }
    if (type && type!=0x72300000) { ctx.r3.u64=0xc0000024; return; }
    if (handle==0xfffffffe && guest_thread->thread_object==0x70001000) {
        if (output) store(output,guest_thread->thread_object,4); ctx.r3.u64=0; return;
    }
    std::lock_guard lock(runtime().mutex);
    ThreadRecord* record=nullptr;
    if (handle==0xfffffffe) {
        for (const auto& item:runtime().records) if (item->object==guest_thread->thread_object) record=item.get();
    } else record=find_thread(handle);
    if (!record) { ctx.r3.u64=0xc0000008; return; }
    if (record->references==UINT32_MAX) throw std::runtime_error("thread reference overflow");
    if (output) store(output,record->object,4); ++record->references; ctx.r3.u64=0;
}
void terminate_guest_thread(PPCContext& ctx) {
    if (guest_thread->thread_object==0x70001000) throw std::runtime_error("guest entry thread terminated");
    throw ThreadExit{ctx.r3.u32};
}
static HANDLE priority_native(const ThreadRuntime& owner,uint32_t object) {
    for (const auto& record:owner.records) if (record->object==object) return record->native;
    throw std::runtime_error("unknown priority thread object");
}
void query_thread_priority(PPCContext& ctx) {
    if (guest_thread->reservation.valid) throw std::runtime_error("priority query during a live reservation");
    auto& owner=runtime();
    std::lock_guard lock(owner.mutex);
    if (ctx.r3.u32==0x70001000) { ctx.r3.s64=owner.entry_priority; return; }
    for (const auto& record:owner.records) if (record->object==ctx.r3.u32) {
        ctx.r3.s64=record->guest_priority; return;
    }
    throw std::runtime_error("unknown priority thread object");
}
void set_thread_priority(PPCContext& ctx) {
    if (guest_thread->reservation.valid) throw std::runtime_error("priority change during a live reservation");
    auto& owner=runtime();
    std::lock_guard lock(owner.mutex);
    if (ctx.r3.u32==0x70001000) {
        const int32_t previous=owner.entry_priority;
        // Guest entry increments remain guest-visible; host main stays above capped workers.
        if (scheduler_options().priorities && !SetThreadPriority(owner.entry_native,THREAD_PRIORITY_HIGHEST))
            throw std::runtime_error("native entry thread priority failed");
        owner.entry_priority=ctx.r4.s32;
        ctx.r3.s64=previous; return;
    }
    const auto native=priority_native(owner,ctx.r3.u32);
    const int32_t increment=ctx.r4.s32;
    const int priority=worker_host_priority(increment);
    if (!SetThreadPriority(native,priority))
        throw std::runtime_error("native thread priority operation failed");
    for (const auto& record:owner.records) if (record->object==ctx.r3.u32) {
        ctx.r3.s64=record->guest_priority;
        record->guest_priority=increment>34 ? 2 : increment>17 ? 1 : increment< -34 ? -2 : increment< -17 ? -1 : 0;
        return;
    }
}
void dereference_thread(PPCContext& ctx) {
    if (ctx.r3.u32==0x70001000) { ctx.r3.u64=0; return; }
    std::lock_guard lock(runtime().mutex);
    for (const auto& record:runtime().records) if (record->object==ctx.r3.u32) {
        if (!record->references) throw std::runtime_error("unbalanced thread reference");
        --record->references; ctx.r3.u64=0; return;
    }
    throw std::runtime_error("unknown thread reference object");
}
void set_thread_affinity(PPCContext& ctx) {
    const uint32_t object=ctx.r3.u32, mask=ctx.r4.u32, output=ctx.r5.u32;
    if (!mask) { ctx.r3.u64=0xc000000d; return; }
    if ((mask&~0x3fu) || !std::has_single_bit(mask)) throw std::runtime_error("unsupported guest processor mask");
    if (output) { if (output%4) throw std::runtime_error("unaligned affinity output"); checked(output,4); }
    std::lock_guard lock(runtime().mutex);
    for (const auto& record:runtime().records) if (record->object==object) {
        const uint32_t field=record->pcr+0x10c;
        if (output && ((output<=field && uint64_t(output)+4>field) ||
            (output<=object+0xbf && uint64_t(output)+4>object+0xbf))) throw std::runtime_error("affinity output overlaps processor state");
        const auto previous=uint32_t(load(field,1));
        if (previous>=6 || load(object+0xbf,1)!=previous) throw std::runtime_error("inconsistent guest processor state");
        const uint32_t cpu=std::countr_zero(mask);
        prefer_processor(record->native,cpu);
        store(field,cpu,1); store(object+0xbf,cpu,1); if (output) store(output,1u<<previous,4);
        ctx.r3.u64=0; return;
    }
    throw std::runtime_error("unknown affinity thread object");
}
static void worker_done(bool new_pool) {
    auto& owner=runtime();
    if (guest_thread->reservation.valid) throw std::runtime_error("worker handoff during a live guest reservation");
    std::lock_guard lock(owner.mutex);
    for (const auto& record:owner.records) if (record->object==guest_thread->thread_object) {
        if (record->wake_armed || record->self_waiting) throw std::runtime_error("duplicate worker suspend handoff");
        record->completion.begin_signal();
        record->wake_armed=!new_pool || scheduler_options().wake_credit;
        worker_trace(2,*record,uint32_t(load(record->object+0xbc,1)),
            record->worker==0x8249EF00 ? 0x8249EF6C : new_pool ? 0x823B614C : 0x824C3A38,record->completion.signaling);
        return;
    }
    throw std::runtime_error("unknown worker suspend handoff thread");
}
static void worker_cycle() {
    if (!current_worker) throw std::runtime_error("worker cycle outside a guest worker");
    if (guest_thread->reservation.valid) throw std::runtime_error("worker cycle during a live guest reservation");
    std::lock_guard lock(runtime().mutex);
    current_worker->completion.begin_cycle();
    worker_trace(10,*current_worker,0,0);
}
void worker_event_signaled(uint32_t handle,uint32_t status) {
    if (!current_worker || (current_worker->worker!=0x8249EF00 && current_worker->worker!=0x823B60C0)) return;
    auto& owner=runtime();
    std::lock_guard lock(owner.mutex);
    if (handle!=load(current_worker->argument+4,4)) return;
    if (status) throw std::runtime_error("worker done event signal failed");
    current_worker->completion.end_signal();
    worker_trace(8,*current_worker,status,0,current_worker->completion.signaling);
    owner.completed.notify_all();
}
struct DispatchWait {
    uint64_t generation=0;
    std::array<std::shared_ptr<ThreadRecord>,3> workers{};
    std::array<uint32_t,3> handles{};
    uint32_t waiting=0;
};
static thread_local std::array<DispatchWait,2> dispatch_waits;
static void begin_dispatch(unsigned pool,uint32_t object) {
    auto& owner=runtime();
    if (guest_thread->reservation.valid) throw std::runtime_error("dispatch during a live guest reservation");
    checked(object,pool ? 72 : 256);
    std::lock_guard lock(owner.mutex);
    auto& dispatch=dispatch_waits[pool];
    dispatch={}; dispatch.generation=++owner.next_dispatch;
    for (unsigned i=0;i<3;++i) {
        const auto handle=uint32_t(load(object+(pool ? 24+i*12 : 232+i*8),4));
        auto* record=find_thread(handle);
        if (!record || record->worker!=(pool ? 0x823B60C0u : 0x8249EF00u) || !record->argument)
            throw std::runtime_error("invalid worker dispatch target");
        checked(record->argument,8);
        const auto done=uint32_t(load(object+(pool ? 60+i*4 : 236+i*8),4));
        if (!done || done!=load(record->argument+4,4) || !retain_native_event(done))
            throw std::runtime_error("invalid worker dispatch done event");
        for (unsigned j=0;j<i;++j) if (dispatch.workers[j].get()==record || dispatch.handles[j]==done)
            throw std::runtime_error("duplicate worker dispatch target/event");
        record->completion.dispatched=dispatch.generation;
        for (const auto& retained:owner.records) if (retained.get()==record) dispatch.workers[i]=retained;
        dispatch.handles[i]=done;
        worker_trace(5,*record,0,0,dispatch.generation);
    }
}
static void begin_wait(unsigned pool,uint32_t handle) {
    auto& owner=runtime();
    std::lock_guard lock(owner.mutex);
    auto& dispatch=dispatch_waits[pool];
    if (!dispatch.generation) throw std::runtime_error("worker wait without dispatch");
    dispatch.waiting=pool ? 7 : 0;
    for (unsigned i=0;i<3;++i) if (pool || dispatch.handles[i]==handle) {
        dispatch.waiting|=1u<<i;
        worker_trace(6,*dispatch.workers[i],0,pool ? 0x823B5E9C : 0x8249F114,dispatch.generation);
    }
    if (!dispatch.waiting) throw std::runtime_error("worker wait uses an unrelated done handle");
}
static void end_wait(unsigned pool,PPCRegister& status) {
    auto& owner=runtime();
    std::unique_lock lock(owner.mutex);
    auto& dispatch=dispatch_waits[pool];
    if (!dispatch.waiting) throw std::runtime_error("worker wait return without begin");
    const uint32_t original=status.u32;
    for (unsigned i=0;i<3;++i) if (dispatch.waiting&(1u<<i))
        worker_trace(7,*dispatch.workers[i],original,pool ? 0x823B5EA0 : 0x8249F114,dispatch.generation);
#ifdef CORE_IMPORT_METRICS
    if (original==0x102) ++(pool ? helper_timeouts : race_timeouts);
#endif
    if (original!=0 && original!=0x102) throw std::runtime_error("worker completion wait failed");
    if (original==0x102) {
        lock.unlock(); report_worker_trace("wait-timeout"); lock.lock();
    }
    if (scheduler_options().completion) {
        const auto finished=[&] {
            for (unsigned i=0;i<3;++i) if ((dispatch.waiting&(1u<<i)) &&
                !dispatch.workers[i]->completion.finished(dispatch.generation)) return false;
            return true;
        };
        // Release the runtime mutex while workers run, signal, and self-suspend. Watchdog remains active.
        if (!owner.completed.wait_for(lock,std::chrono::seconds(30),finished)) {
            lock.unlock();
            diagnostic_log("SCHED_STALL pool=0x%08X generation=%llu wait_status=0x%08X timeout_ms=30000\n",
                pool ? 0x823B60C0 : 0x8249EF00,dispatch.generation,original);
            report_worker_trace("completion-stall");
            throw std::runtime_error("worker completion diagnostic timeout");
        }
        // A timeout consumed no auto-reset signal. Consume the real signal(s) before reporting success.
        for (unsigned i=0;i<3;++i) if (dispatch.waiting&(1u<<i)) {
            auto event=retain_native_event(dispatch.handles[i]);
            if (!event) throw std::runtime_error("completed worker lost its done event");
            const auto result=WaitForSingleObject(event.get(),0);
            if (result!=WAIT_OBJECT_0 && (original==0x102 || result!=WAIT_TIMEOUT))
                throw std::runtime_error("completed worker has no done event");
        }
        status.u64=0;
        for (unsigned i=0;i<3;++i) if (dispatch.waiting&(1u<<i))
            worker_trace(9,*dispatch.workers[i],status.u32,0,dispatch.generation);
    }
    dispatch.waiting=0;
    lock.unlock();
}
void report_worker_trace(const char* reason) {
#ifdef CORE_IMPORT_METRICS
    if (!threads) return;
    WorkerTraceRing snapshot;
    { std::lock_guard lock(threads->mutex); snapshot=worker_ring; }
    diagnostic_log("WTRACE_DUMP reason=%s next=%llu\n",reason,snapshot.next);
    static const char* operations[]={"unknown","resume","arm","self_suspend","woke","dispatch","wait_begin","wait_end","signal","barrier_end","cycle"};
    for (uint64_t i=snapshot.next>1024 ? snapshot.next-1024 : 0;i<snapshot.next;++i) {
        const auto& e=snapshot.entries[i%1024];
        diagnostic_log("WTRACE us=%lld op=%s id=%u count=%u armed=%u credit=%u waiting=%u by=0x%08X lr=0x%08X worker=0x%08X handle=0x%08X generation=%llu cycle=%llu status=0x%08X\n",
            e.us,operations[e.op],e.id,e.count,e.flags&1,(e.flags>>1)&1,(e.flags>>2)&1,e.by,e.lr,
            e.worker,e.handle,e.generation,e.cycle,(e.op==7 || e.op==9) ? e.count : 0);
    }
#endif
}
void report_worker_timeouts(const char* boundary) {
#ifdef CORE_IMPORT_METRICS
    if (!threads) return;
    std::lock_guard lock(threads->mutex);
    if (std::string_view(boundary)=="begin") race_timeouts=helper_timeouts=0;
    diagnostic_log("SCHED_COUNTERS boundary=%s race_timeouts=%llu collision_timeouts=%llu\n",boundary,race_timeouts,helper_timeouts);
#endif
}
}

void WorkerDoneMidAsmHook() { core::worker_done(false); }
void RaceWorkerDoneMidAsmHook() { core::worker_done(true); }
void HelperDoneMidAsmHook() { core::worker_done(true); }
void WorkerCycleMidAsmHook() { core::worker_cycle(); }
void RaceDispatchMidAsmHook(PPCRegister& object) { core::begin_dispatch(0,object.u32); }
void HelperDispatchMidAsmHook(PPCRegister& object) { core::begin_dispatch(1,object.u32); }
void RaceWaitMidAsmHook(PPCRegister& handle) { core::begin_wait(0,handle.u32); }
void RaceWaitDoneMidAsmHook(PPCRegister& status) { core::end_wait(0,status); }
void WorkShareWaitMidAsmHook(PPCRegister&) { core::begin_wait(1,0); }
void WorkShareWaitDoneMidAsmHook(PPCRegister& status) { core::end_wait(1,status); }
