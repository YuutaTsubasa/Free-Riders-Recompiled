// SPDX-License-Identifier: GPL-3.0-or-later
#include <Windows.h>
#include "runtime.h"
#include "guest_services.h"
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <thread>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)

static BOOL WINAPI staged_ReadFile(HANDLE,void*,DWORD,DWORD*,OVERLAPPED*);
static BOOL WINAPI staged_SetEvent(HANDLE);
static BOOL WINAPI staged_GetOverlappedResult(HANDLE,OVERLAPPED*,DWORD*,BOOL);
// Exercise the real callers, with deterministic native IO/completion checkpoints.
#define ReadFile staged_ReadFile
#define SetEvent staged_SetEvent
#define GetOverlappedResult staged_GetOverlappedResult
#include "../src/guest_files.cpp"
#undef ReadFile
#undef SetEvent
#undef GetOverlappedResult

static GuestMemory* test_memory;
static std::map<uint32_t,std::shared_ptr<void>> events;
static uint32_t next_event=0x71000004;
static DWORD injected_error=0;
static bool checkpoints=false,physical=false;
static uint32_t output=0,io_output=0;
static HANDLE entered=nullptr,resume_read=nullptr,completion=nullptr;
static std::atomic<unsigned> payload_before_status{0},status_before_event{0};
static std::atomic<bool> checkpoint_failed{false};
static bool fatal_expected=false;

namespace core {
uint64_t load(uint32_t address,unsigned width) {
    uint8_t bytes[8]{}; guest_thread->memory->read(address,bytes,width);
    uint64_t value=0; for (unsigned i=0;i<width;++i) value=(value<<8)|bytes[i];
    return value;
}
void store(uint32_t address,uint64_t value,unsigned width) {
    uint8_t bytes[8]{}; for (unsigned i=0;i<width;++i) bytes[i]=uint8_t(value>>((width-1-i)*8));
    guest_thread->memory->write(address,bytes,width);
}
void event_create(PPCContext& ctx) {
    auto event=std::shared_ptr<void>(CreateEventW(nullptr,TRUE,FALSE,nullptr),[](void* p){CloseHandle(p);});
    CHECK(event); events.emplace(next_event,event); store(ctx.r3.u32,next_event,4); next_event+=4; ctx.r3.u64=0;
}
std::shared_ptr<void> retain_native_event(uint32_t handle) {
    const auto found=events.find(handle); return found==events.end() ? nullptr : found->second;
}
bool close_native_object(PPCContext& ctx) {
    if (!events.erase(ctx.r3.u32)) return false;
    ctx.r3.u64=0; return true;
}
bool close_guest_thread(PPCContext&) { return false; }
[[noreturn]] void fail_native_worker(const char*) {
    const bool untouched=test_memory->base()[output]==0x5a &&
        test_memory->base()[io_output+2]==1 && test_memory->base()[io_output+3]==3 &&
        WaitForSingleObject(completion,0)==WAIT_TIMEOUT;
    ExitProcess(fatal_expected && untouched ? 42 : 43);
}
}

static bool free_rejected() {
    try {
        if (physical) test_memory->free_physical(output&~4095u);
        else test_memory->decommit_virtual(output&~4095u,4096,true);
    } catch (const std::runtime_error&) { return true; }
    return false;
}
static LONG CALLBACK status_guard(EXCEPTION_POINTERS* exception) {
    if (!checkpoints || exception->ExceptionRecord->ExceptionCode!=EXCEPTION_GUARD_PAGE ||
        exception->ExceptionRecord->ExceptionInformation[1]<uintptr_t(test_memory->base()+io_output) ||
        exception->ExceptionRecord->ExceptionInformation[1]>=uintptr_t(test_memory->base()+io_output+8))
        return EXCEPTION_CONTINUE_SEARCH;
    // PAGE_GUARD traps the first status write, before it executes.
    if (std::memcmp(test_memory->base()+output,"abc",3) || test_memory->base()[output+3]!=0x5a ||
        WaitForSingleObject(completion,0)!=WAIT_TIMEOUT || !free_rejected()) checkpoint_failed=true;
    ++payload_before_status;
    return EXCEPTION_CONTINUE_EXECUTION;
}
static BOOL WINAPI staged_ReadFile(HANDLE file,void* target,DWORD length,DWORD* bytes,OVERLAPPED* native) {
    if (checkpoints || injected_error) {
        CHECK(target!=test_memory->base()+output);
        CHECK(test_memory->base()[output]==0x5a);
    }
    if (injected_error) {
        if (length) static_cast<uint8_t*>(target)[0]=0xee;
        *bytes=0; SetLastError(native ? ERROR_IO_PENDING : injected_error); return FALSE;
    }
    if (checkpoints) {
        SetEvent(entered);
        CHECK(WaitForSingleObject(resume_read,5000)==WAIT_OBJECT_0);
        DWORD old=0;
        CHECK(VirtualProtect(test_memory->base()+io_output,4096,PAGE_READWRITE|PAGE_GUARD,&old));
    }
    return ReadFile(file,target,length,bytes,native);
}
static BOOL WINAPI staged_GetOverlappedResult(HANDLE file,OVERLAPPED* native,DWORD* bytes,BOOL wait) {
    if (injected_error) { *bytes=0; SetLastError(injected_error); return FALSE; }
    return GetOverlappedResult(file,native,bytes,wait);
}
static BOOL WINAPI staged_SetEvent(HANDLE event) {
    if (checkpoints && event==completion) {
        if (std::memcmp(test_memory->base()+output,"abc",3) ||
            std::memcmp(test_memory->base()+io_output,"\0\0\0\0\0\0\0\3",8) ||
            WaitForSingleObject(event,0)!=WAIT_TIMEOUT || !free_rejected()) checkpoint_failed=true;
        ++status_before_event;
    }
    return SetEvent(event);
}

void test_guest_files(GuestMemory&);

static void lifetime_read(bool async,bool use_physical,bool no_io=false) {
    GuestMemory memory; test_memory=&memory;
    memory.commit(0x2000,0x2000);
    GuestThreadState state{}; state.memory=&memory; guest_thread=&state;
    const auto root=std::filesystem::current_path()/("staging-test-"+std::to_string(GetCurrentProcessId()));
    CHECK(std::filesystem::create_directory(root));
    struct Cleanup { std::filesystem::path p; ~Cleanup(){std::filesystem::remove_all(p);} } cleanup{root};
    std::ofstream(root/"read.bin",std::ios::binary)<<"abcdef";
    auto owner=std::make_unique<core::GuestFiles>(root);
    auto& files=*owner; state.files=&files;
    const char path[]="game:/read.bin";
    memory.write(0x2000,path,sizeof(path));
    PPCContext ctx{}; ctx.r3.u64=0x2100; ctx.r4.u64=0x2000; core::init_ansi_string(ctx);
    core::store(0x2200,0xfffffffd,4); core::store(0x2204,0x2100,4); core::store(0x2208,0x40,4);
    ctx={}; ctx.r1.u64=0x2400; core::store(0x2454,async ? 0x40 : 0x60,4);
    ctx.r3.u64=0x2300; ctx.r4.u64=0x80120089; ctx.r5.u64=0x2200; ctx.r6.u64=0x2310;
    ctx.r9.u64=1; ctx.r10.u64=1; files.open(ctx); CHECK(ctx.r3.u32==0);
    const auto file=core::load(0x2300,4);
    ctx={}; ctx.r3.u64=0x2320; core::event_create(ctx);
    const auto event=core::load(0x2320,4); auto retained=core::retain_native_event(uint32_t(event));
    completion=retained.get();
    physical=use_physical;
    const auto allocation=physical ? memory.allocate_physical(4096) : memory.allocate_virtual(4096,false);
    output=allocation+1; io_output=memory.allocate_virtual(4096,false);
    std::vector<uint8_t> sentinel(16,0x5a); memory.write(output,sentinel.data(),sentinel.size());
    memory.write(io_output,sentinel.data(),8); core::store(0x2700,0,8);
    entered=CreateEventW(nullptr,TRUE,FALSE,nullptr); resume_read=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    CHECK(entered && resume_read);
    checkpoints=!injected_error && !no_io;
    auto guard=AddVectoredExceptionHandler(1,status_guard); CHECK(guard);
    ctx={}; ctx.r3.u64=file; ctx.r4.u64=async ? event : 0; ctx.r7.u64=no_io ? 0 : io_output;
    ctx.r8.u64=output; ctx.r9.u64=3; ctx.r10.u64=0x2700;
    std::exception_ptr failure;
    std::thread reader([&]{
        GuestThreadState worker{}; worker.memory=&memory; worker.files=&files; guest_thread=&worker;
        try { files.read(ctx); } catch (...) { failure=std::current_exception(); }
    });
    if (checkpoints) {
        CHECK(WaitForSingleObject(entered,5000)==WAIT_OBJECT_0);
        CHECK(free_rejected());
        CHECK(memory.is_committed(allocation,4096));
        CHECK(std::memcmp(memory.base()+output,sentinel.data(),16)==0);
        CHECK(WaitForSingleObject(completion,0)==WAIT_TIMEOUT);
        SetEvent(resume_read);
    }
    reader.join();
    if (async) {
        CHECK(!failure && ctx.r3.u32==0x103);
        CHECK(WaitForSingleObject(completion,5000)==WAIT_OBJECT_0);
    } else if (injected_error) {
        CHECK(failure && std::memcmp(memory.base()+output,sentinel.data(),16)==0 &&
              std::memcmp(memory.base()+io_output,sentinel.data(),8)==0);
    } else CHECK(!failure && ctx.r3.u32==0);
    if (!injected_error) CHECK(std::memcmp(memory.base()+output,"abc",3)==0 && memory.base()[output+3]==0x5a);
    ctx={}; ctx.r3.u64=file; files.close(ctx);
    owner.reset(); // Join outstanding callbacks before releasing/reusing guest mappings.
    const bool freed=physical ? memory.free_physical(allocation) : memory.decommit_virtual(allocation,4096,true);
    CHECK(freed && !memory.is_committed(allocation,4096));
    const auto reused=physical ? memory.allocate_physical(4096) : memory.allocate_virtual(4096,false);
    CHECK(reused==allocation); memory.write(output,sentinel.data(),16);
    CHECK(memory.base()[output]==0x5a && !checkpoint_failed);
    checkpoints=false; RemoveVectoredExceptionHandler(guard);
    CloseHandle(entered); CloseHandle(resume_read);
    ctx={}; ctx.r3.u64=event; CHECK(core::close_native_object(ctx));
    guest_thread=nullptr;
}

static void benchmark() {
    GuestMemory memory; memory.commit(0x10000,1024*1024+4096);
    std::cout<<"bytes,iterations,direct_ns,staged_ns,extra_ns\n";
    for (uint32_t bytes:{0u,512u,4096u,65536u,1048576u}) {
        std::vector<uint8_t> source(bytes,0x61);
        const unsigned iterations=bytes>=65536 ? 1000 : 20000;
        double direct=0,staged=0;
        for (unsigned round=0;round<6;++round) {
            const bool stage=round%2;
            const auto start=std::chrono::steady_clock::now();
            for (unsigned i=0;i<iterations;++i) {
                if (stage) {
                    auto buffer=core::file_staging(bytes,4095);
                    if (bytes) std::memcpy(buffer.get(),source.data(),bytes);
                    core::publish_file_read(memory,0x10001,buffer.get(),bytes,0x10000+1048576+128,0);
                } else core::publish_file_read(memory,0x10001,source.data(),bytes,0x10000+1048576+128,0);
            }
            const double ns=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-start).count()/iterations;
            (stage ? staged : direct)+=ns/3;
        }
        CHECK(!bytes || memory.base()[0x10001]==0x61);
        std::cout<<bytes<<','<<iterations<<','<<direct<<','<<staged<<','<<staged-direct<<'\n';
    }
}
int main(int argc,char** argv) {
    try {
        if (argc>1 && std::string(argv[1])=="--benchmark") { benchmark(); return 0; }
        if (argc>1) {
            injected_error=std::string(argv[1])=="--cancel" ? ERROR_OPERATION_ABORTED : ERROR_READ_FAULT;
            fatal_expected=true; lifetime_read(true,false); return 1;
        }
        {
            GuestMemory memory; memory.commit(0x1000,0x10000);
            GuestThreadState state{}; state.memory=&memory; guest_thread=&state;
            test_guest_files(memory); guest_thread=nullptr;
        }
        for (bool async:{false,true}) for (bool use_physical:{false,true}) lifetime_read(async,use_physical);
        CHECK(payload_before_status==4 && status_before_event==2);
        lifetime_read(false,false,true);
        for (DWORD error:{DWORD(ERROR_READ_FAULT),DWORD(ERROR_OPERATION_ABORTED)}) {
            injected_error=error; lifetime_read(false,false);
        }
        injected_error=0;
        for (const char* mode:{"--error","--cancel"}) {
            std::string command="\""+std::string(argv[0])+"\" "+mode;
            STARTUPINFOA startup{}; startup.cb=sizeof(startup); PROCESS_INFORMATION process{};
            CHECK(CreateProcessA(nullptr,command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&startup,&process));
            CHECK(WaitForSingleObject(process.hProcess,10000)==WAIT_OBJECT_0);
            DWORD code=0; CHECK(GetExitCodeProcess(process.hProcess,&code));
            CloseHandle(process.hThread); CloseHandle(process.hProcess); CHECK(code==42);
        }
        std::cout<<"File staging checks passed\n";
    } catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
}
