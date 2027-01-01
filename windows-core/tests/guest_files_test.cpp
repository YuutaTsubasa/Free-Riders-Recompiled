// SPDX-License-Identifier: GPL-3.0-or-later
#include "guest_files.h"
#include "runtime.h"
#include "guest_services.h"
#include <Windows.h>
#include <fstream>
#include <cstring>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)

void test_guest_files(GuestMemory& memory) {
    const auto root=std::filesystem::current_path()/("file-test-"+std::to_string(GetCurrentProcessId()));
    CHECK(std::filesystem::create_directory(root));
    struct Cleanup { std::filesystem::path root; ~Cleanup() { std::filesystem::remove_all(root); } } cleanup{root};
    std::filesystem::create_directory(root/"Shader");
    std::ofstream(root/"Shader"/"MiXeD.bin",std::ios::binary)<<"abcdef";
    core::GuestFiles files(root);
    CHECK(files.resolve("GAME:/shader/mixed.BIN")==std::filesystem::canonical(root/"Shader"/"MiXeD.bin"));
    CHECK(files.resolve("game:\\SHADER\\MIXED.bin")==std::filesystem::canonical(root/"Shader"/"MiXeD.bin"));
    for (const auto* bad:{"game:/../outside","game:/Shader/../../outside","game:/Shader/./MiXeD.bin",
                          "game:/Shader/MiXeD.bin:stream","game:/Shader/","game:/Shader//MiXeD.bin","C:/outside"}) {
        bool rejected=false;
        try { files.resolve(bad); } catch (const std::runtime_error&) { rejected=true; }
        CHECK(rejected);
    }
    CHECK(files.resolve("game:/Shader/missing").empty());
    // The mount's directory index is a snapshot, including negative lookup results.
    std::ofstream(root/"Shader"/"late.bin")<<"later";
    CHECK(files.resolve("game:/Shader/late.bin").empty());
    guest_thread->files=&files;
    PPCContext ctx{};
    const char path[]="game:\\shader\\mixed.bin";
    memory.write(0x2000,path,sizeof(path));
    ctx.r3.u64=0x2100; ctx.r4.u64=0x2000; core::init_ansi_string(ctx);
    CHECK(core::load(0x2100,2)==sizeof(path)-1 && core::load(0x2102,2)==sizeof(path));
    core::store(0x2200,0xfffffffd,4); core::store(0x2204,0x2100,4); core::store(0x2208,0x40,4);
    auto open=[&](uint32_t access,uint32_t options=0x60) {
        ctx={}; ctx.r1.u64=0x2400; core::store(0x2454,options,4);
        ctx.r3.u64=0x2300; ctx.r4.u64=access; ctx.r5.u64=0x2200; ctx.r6.u64=0x2310;
        ctx.r9.u64=1; ctx.r10.u64=1; core::file_open(ctx);
    };
    open(0x80100080);
    CHECK(ctx.r3.u32==0 && core::load(0x2310,4)==0 && core::load(0x2314,4)==1);
    const auto handle=core::load(0x2300,4);
    ctx={}; ctx.r3.u64=handle; ctx.r4.u64=0x2310; ctx.r5.u64=0x2500; ctx.r6.u64=56; ctx.r7.u64=34;
    core::file_query(ctx);
    CHECK(ctx.r3.u32==0 && core::load(0x2528,8)==6 && core::load(0x2314,4)==56);
    ctx={}; ctx.r3.u64=0x2200; ctx.r4.u64=0x2800;
    core::file_query_full_attributes(ctx);
    CHECK(ctx.r3.u32==0 && core::load(0x2828,8)==6 && core::load(0x2834,4)==0);
    CHECK(core::load(0x2800,8)==core::load(0x2500,8) && !(core::load(0x2830,4)&FILE_ATTRIBUTE_DIRECTORY));
    for (const auto* query_path:{"game:/Shader", "game:/Shader/missing"}) {
        memory.write(0x2900,query_path,std::strlen(query_path)+1);
        ctx={}; ctx.r3.u64=0x2100; ctx.r4.u64=0x2900; core::init_ansi_string(ctx);
        core::store(0x2800,0x12345678,4); ctx.r3.u64=0x2200; ctx.r4.u64=0x2800;
        core::file_query_full_attributes(ctx);
        if (std::strstr(query_path,"missing")) CHECK(ctx.r3.u32==0xc0000034 && core::load(0x2800,4)==0x12345678);
        else CHECK(ctx.r3.u32==0 && (core::load(0x2830,4)&FILE_ATTRIBUTE_DIRECTORY));
    }
    ctx={}; ctx.r3.u64=0x2100; ctx.r4.u64=0x2000; core::init_ansi_string(ctx);
    ctx.r3.u64=0x2200; ctx.r4.u64=0xfffffff0;
    bool bad_attributes=false;
    try { core::file_query_full_attributes(ctx); } catch (const std::runtime_error&) { bad_attributes=true; }
    CHECK(bad_attributes);
    ctx={}; ctx.r3.u64=handle; ctx.r4.u64=0x2310; ctx.r5.u64=0x2500; ctx.r7.u64=34;
    core::store(0x2500,0x12345678,4); ctx.r6.u64=55; ctx.r3.u64=handle;
    core::file_query(ctx); CHECK(ctx.r3.u32==0xc0000004 && core::load(0x2500,4)==0x12345678);
    auto read=[&](uint32_t length,uint32_t offset) {
        ctx={}; ctx.r3.u64=handle; ctx.r7.u64=0x2310; ctx.r8.u64=0x2600; ctx.r9.u64=length; ctx.r10.u64=offset;
        core::file_read(ctx);
    };
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    // Only the reference backend updates page versions.
    auto watched=memory.watch(0x2600,4);
#endif
    auto reserved=memory.load_reserved(0x2600,4,guest_thread->reservation);
    read(4,0); CHECK(ctx.r3.u32==0 && core::load(0x2600,4)==0x61626364 && core::load(0x2314,4)==4);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    CHECK(memory.written_since(watched));
#endif
    CHECK(!memory.store_conditional(0x2600,reserved,4,guest_thread->reservation));
    read(4,0); CHECK(ctx.r3.u32==0 && core::load(0x2600,2)==0x6566 && core::load(0x2314,4)==2);
    CHECK(core::load(0x2602,2)==0x6364);
    read(4,0); CHECK(ctx.r3.u32==0xc0000011 && core::load(0x2314,4)==0);
    CHECK(core::load(0x2600,4)==0x65666364);
    read(0,0); CHECK(ctx.r3.u32==0 && core::load(0x2310,8)==0);
    core::store(0x2700,1,8); read(3,0x2700);
    CHECK(ctx.r3.u32==0 && core::load(0x2600,3)==0x626364);
    core::store(0x2700,0xffffffffffffffffull,8); read(3,0x2700); CHECK(ctx.r3.u32==0xc000000d);
    auto seek=[&](uint64_t position) {
        core::store(0x2700,position,8);
        ctx={}; ctx.r3.u64=handle; ctx.r4.u64=0x2310; ctx.r5.u64=0x2700; ctx.r6.u64=8; ctx.r7.u64=14;
        core::file_set_information(ctx);
    };
    seek(2); CHECK(ctx.r3.u32==0 && core::load(0x2310,8)==0);
    read(2,0); CHECK(ctx.r3.u32==0 && core::load(0x2600,2)==0x6364);
    core::store(0x2310,0x12345678,4); seek(UINT64_MAX);
    CHECK(ctx.r3.u32==0xc000000d && core::load(0x2310,4)==0x12345678);
    read(1,0); CHECK(ctx.r3.u32==0 && core::load(0x2600,1)==0x65);
    ctx={}; ctx.r3.u64=handle; core::file_close(ctx); CHECK(ctx.r3.u32==0);
    ctx.r3.u64=handle; core::file_close(ctx); CHECK(ctx.r3.u32==0xc0000008);
    bool rejected=false;
    try { open(0xC0100080); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected);
    ctx={}; ctx.r3.u64=0x2320; core::event_create(ctx);
    CHECK(ctx.r3.u32==0);
    const uint32_t event=uint32_t(core::load(0x2320,4));
    auto native_event=core::retain_native_event(event); CHECK(native_event);
    for (uint32_t options:{0x40u,0x48u}) {
        open(0x80120089,options);
        CHECK(ctx.r3.u32==0);
        const uint32_t async_handle=uint32_t(core::load(0x2300,4));
        core::store(0x2700,0,8);
        ctx={}; ctx.r3.u64=async_handle; ctx.r4.u64=event; ctx.r7.u64=0x2310;
        ctx.r8.u64=0x3000; ctx.r9.u64=options==0x48 ? 512 : 3; ctx.r10.u64=0x2700;
        if (options==0x48) {
            ctx.r9.u64=511; rejected=false;
            try { core::file_read(ctx); } catch (const std::runtime_error&) { rejected=true; }
            CHECK(rejected); ctx.r9.u64=512;
            ctx.r8.u64=0x3001; rejected=false;
            try { core::file_read(ctx); } catch (const std::runtime_error&) { rejected=true; }
            CHECK(rejected); ctx.r8.u64=0x3000;
        }
        core::file_read(ctx); CHECK(ctx.r3.u32==0x103);
        CHECK(WaitForSingleObject(native_event.get(),5000)==WAIT_OBJECT_0);
        CHECK(core::load(0x2310,4)==0 && core::load(0x2314,4)==(options==0x48 ? 6 : 3));
        CHECK(core::load(0x3000,3)==0x616263);
        for (uint32_t length:{options==0x48 ? 512u : 3u,0u}) {
            core::store(0x2700,512,8); core::store(0x3000,0x12345678,4);
            ctx={}; ctx.r3.u64=async_handle; ctx.r4.u64=event; ctx.r7.u64=0x2310;
            ctx.r8.u64=0x3000; ctx.r9.u64=length; ctx.r10.u64=0x2700;
            core::file_read(ctx); CHECK(ctx.r3.u32==0x103);
            CHECK(WaitForSingleObject(native_event.get(),5000)==WAIT_OBJECT_0);
            CHECK(core::load(0x2310,4)==(length ? 0xc0000011u : 0u) && core::load(0x2314,4)==0);
            CHECK(core::load(0x3000,4)==0x12345678);
        }
        core::store(0x2700,0,8);
        ctx={}; ctx.r3.u64=async_handle; ctx.r4.u64=event; ctx.r7.u64=0x2310;
        ctx.r8.u64=0x3000; ctx.r9.u64=options==0x48 ? 512 : 3; ctx.r10.u64=0x2700;
        core::file_read(ctx); CHECK(ctx.r3.u32==0x103);
        ctx={}; ctx.r3.u64=async_handle; core::file_close(ctx); CHECK(ctx.r3.u32==0);
        CHECK(WaitForSingleObject(native_event.get(),5000)==WAIT_OBJECT_0);
        CHECK(core::load(0x2310,4)==0 && core::load(0x3000,3)==0x616263);
    }
    ctx={}; ctx.r3.u64=event; CHECK(core::close_native_object(ctx) && ctx.r3.u32==0);
    ctx={}; ctx.r3.u64=0x2100; core::init_ansi_string(ctx); CHECK(core::load(0x2100,8)==0);
    guest_thread->files=nullptr;
}
