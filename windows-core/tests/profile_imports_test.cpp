// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime.h"
#include "guest_files.h"
#include <Windows.h>
#include <filesystem>
#include <fstream>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)

void test_profile_imports(GuestMemory& memory) {
    namespace fs=std::filesystem;
    const auto root=fs::current_path()/("profile-imports-"+std::to_string(GetCurrentProcessId()));
    CHECK(fs::create_directory(root));
    struct Cleanup { fs::path p; ~Cleanup() { std::error_code error; fs::remove_all(p,error); } } cleanup{root};
    fs::create_directory(root/"assets"); _putenv_s("CORE_SAVE_DIRECTORY",(root/"save").string().c_str());
    core::GuestFiles files(root/"assets"); guest_thread->files=&files;
    PPCContext ctx{}; __imp__XamUserGetSigninState(ctx,memory.base()); CHECK(ctx.r3.u32==1);
    ctx={}; ctx.r5.u64=0x1500; __imp__XamUserGetXUID(ctx,memory.base()); CHECK(ctx.r3.u32==0 && core::load(0x1500,8)==0xe000c56ddffd8ea0ull);
    ctx={}; ctx.r4.u64=0x1500; ctx.r5.u64=16; __imp__XamUserGetName(ctx,memory.base()); CHECK(ctx.r3.u32==0 && core::load(0x1500,4)==0x506c6179);
    const uint8_t empty_content[0x134]{};
    memory.write(0x1600,"sav",4); memory.write(0x1700,empty_content,sizeof(empty_content)); core::store(0x1700,1,4); core::store(0x1704,1,4);
    memory.write(0x1808,"SfrAllData.sav",14);
    ctx={}; ctx.r1.u64=0x2000; core::store(0x2054,0,4); ctx.r4.u64=0x1600; ctx.r5.u64=0x1700; ctx.r6.u64=4;
    __imp__XamContentCreateEx(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    ctx={}; ctx.r3.u64=1; ctx.r4.u64=0x2400; __imp__XamContentGetDeviceData(ctx,memory.base()); CHECK(ctx.r3.u32==0 && core::load(0x2400,4)==1);
    ctx={}; ctx.r4.u64=1; ctx.r5.u64=1; ctx.r7.u64=1; ctx.r8.u64=0x1500; ctx.r9.u64=0x1504;
    __imp__XamContentCreateEnumerator(ctx,memory.base()); CHECK(ctx.r3.u32==0); const auto enumeration=core::load(0x1504,4);
    ctx={}; ctx.r3.u64=enumeration; ctx.r5.u64=0x2400; ctx.r6.u64=0x134; ctx.r7.u64=0x1500;
    __imp__XamEnumerate(ctx,memory.base()); CHECK(ctx.r3.u32==0 && core::load(0x1500,4)==1);
    ctx={}; ctx.r3.u64=enumeration; __imp__NtClose(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    memory.write(0x1900,"sav:/SfrAllData.sav",20);
    ctx={}; ctx.r3.u64=0x1950; ctx.r4.u64=0x1900; __imp__RtlInitAnsiString(ctx,memory.base());
    core::store(0x1960,0xfffffffd,4); core::store(0x1964,0x1950,4); core::store(0x1968,0x40,4);
    ctx={}; ctx.r1.u64=0x2000; core::store(0x2054,0x60,4); ctx.r3.u64=0x1500; ctx.r4.u64=0xc0110083;
    ctx.r5.u64=0x1960; ctx.r6.u64=0x1510; ctx.r9.u64=7; ctx.r10.u64=3;
    __imp__NtCreateFile(ctx,memory.base()); CHECK(ctx.r3.u32==0); const auto handle=core::load(0x1500,4);
    memory.write(0x2500,"save1",5); core::store(0x1508,0,8);
    ctx={}; ctx.r3.u64=handle; ctx.r7.u64=0x1510; ctx.r8.u64=0x2500; ctx.r9.u64=5; ctx.r10.u64=0x1508;
    __imp__NtWriteFile(ctx,memory.base()); CHECK(ctx.r3.u32==0 && core::load(0x1514,4)==5);
    ctx={}; ctx.r3.u64=handle; ctx.r4.u64=0x1510; __imp__NtFlushBuffersFile(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    ctx={}; ctx.r3.u64=handle; __imp__NtClose(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    ctx={}; ctx.r3.u64=0x1500; ctx.r4.u64=0x80120089; ctx.r5.u64=0x1960; ctx.r6.u64=0x1510; ctx.r7.u64=7; ctx.r8.u64=0x60;
    __imp__NtOpenFile(ctx,memory.base()); CHECK(ctx.r3.u32==0); const auto read=core::load(0x1500,4);
    ctx={}; ctx.r3.u64=read; ctx.r7.u64=0x1510; ctx.r8.u64=0x2600; ctx.r9.u64=5; ctx.r10.u64=0x1508;
    __imp__NtReadFile(ctx,memory.base()); CHECK(ctx.r3.u32==0 && core::load(0x2600,5)==0x7361766531ull);
    ctx={}; ctx.r3.u64=read; __imp__NtClose(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    ctx={}; ctx.r3.u64=0x1600; __imp__XamContentClose(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    guest_thread->files=nullptr;
}
