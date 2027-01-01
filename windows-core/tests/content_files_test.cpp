// SPDX-License-Identifier: GPL-3.0-or-later
#include <Windows.h>
#include "runtime.h"
#include "guest_files.h"
#include "guest_services.h"
#include "content_files.h"
#include "local_profile.h"
#include "settings.h"
#include "achievements.h"
#include <fstream>
#include <iostream>
#include <iterator>
#include <thread>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)

// Host-only fixture: exercise the actual services and file routers without generated game code.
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
void call_indirect(PPCContext&,uint8_t*,uint32_t) { throw std::runtime_error("unexpected guest callback"); }
bool close_guest_thread(PPCContext&) { return false; }
std::shared_ptr<void> retain_native_thread(uint32_t,bool) { return {}; }
void worker_event_signaled(uint32_t,uint32_t) {}
uint64_t guest_system_time() { return 0; }
[[noreturn]] void fail_native_worker(const char* reason) { throw std::runtime_error(reason); }
}
void test_avatar_imports();
namespace fs=std::filesystem;
static void string_at(GuestMemory& memory,uint32_t at,const std::string& s) { memory.write(at,s.c_str(),s.size()+1); }
static std::string contents(const fs::path& path) { std::ifstream in(path,std::ios::binary); CHECK(in); return {std::istreambuf_iterator<char>(in),{}}; }
static uint32_t attributes(GuestMemory& memory,const std::string& path) {
    string_at(memory,0x2000,path);
    PPCContext ctx{}; ctx.r3.u64=0x2100; ctx.r4.u64=0x2000; core::init_ansi_string(ctx);
    core::store(0x2200,0xfffffffd,4); core::store(0x2204,0x2100,4); core::store(0x2208,0x40,4);
    return 0x2200;
}
static uint32_t open(GuestMemory& memory,std::string path,uint32_t mode,bool writable=true,uint32_t options=0x60) {
    PPCContext ctx{}; ctx.r1.u64=0x1800; core::store(0x1854,options,4);
    ctx.r3.u64=0x2300; ctx.r4.u64=writable ? 0xc0110083 : 0x80120089;
    ctx.r5.u64=attributes(memory,path); ctx.r6.u64=0x2310; ctx.r9.u64=7; ctx.r10.u64=mode;
    core::file_open(ctx); CHECK(ctx.r3.u32==0); return uint32_t(core::load(0x2300,4));
}
static uint32_t transfer(uint32_t handle,bool writing,uint32_t length,uint64_t offset=UINT64_MAX-1,uint32_t event=0) {
    core::store(0x2500,offset,8); PPCContext ctx{};
    ctx.r3.u64=handle; ctx.r4.u64=event; ctx.r7.u64=0x2310; ctx.r8.u64=0x3000; ctx.r9.u64=length; ctx.r10.u64=0x2500;
    if (writing) core::file_write(ctx); else core::file_read(ctx);
    CHECK(core::load(0x2310,4)==ctx.r3.u32); return ctx.r3.u32;
}
static void close(uint32_t handle) { PPCContext ctx{}; ctx.r3.u64=handle; core::file_close(ctx); CHECK(ctx.r3.u32==0); }
static uint32_t package(uint32_t mode,uint32_t overlapped=0) {
    PPCContext ctx{}; ctx.r1.u64=0x1800; core::store(0x1854,overlapped,4);
    ctx.r4.u64=0x2600; ctx.r5.u64=0x2700; ctx.r6.u64=mode; ctx.r7.u64=0x2340; ctx.r8.u64=0x2344;
    core::content_create(ctx); return ctx.r3.u32;
}
static void unmount() { PPCContext ctx{}; ctx.r3.u64=0x2600; core::content_close(ctx); CHECK(ctx.r3.u32==0); }
static void service_profile(GuestMemory& memory,bool enabled) {
    PPCContext ctx{};
    for (uint32_t user=0;user<4;++user) {
        const bool ours=enabled && !user;
        ctx={}; ctx.r3.u64=user; core::user_signin(ctx); CHECK(ctx.r3.u32==uint32_t(ours));
        core::store(0x2400,0x12345678,4); ctx={}; ctx.r3.u64=user; ctx.r4.u64=0x2400; ctx.r5.u64=16;
        core::user_name(ctx); CHECK(ctx.r3.u32==(ours ? 0u : 0x525u));
        CHECK(ours ? std::string(reinterpret_cast<char*>(memory.base()+0x2400))=="Player" : core::load(0x2400,4)==0x12345678);
        ctx={}; ctx.r3.u64=user; ctx.r5.u64=0x2400; core::user_xuid(ctx);
        CHECK(ctx.r3.u32==(ours ? 0u : 0x525u)); if (ours) CHECK(core::load(0x2400,8)==0xe000c56ddffd8ea0ull);
        ctx={}; ctx.r3.u64=user; ctx.r5.u64=0x2400; core::user_privilege(ctx);
        CHECK(ctx.r3.u32==(ours ? 0u : 0x525u) && core::load(0x2400,4)==1);
    }
    ctx={}; ctx.r8.u64=0x2400; core::device_selector(ctx); CHECK(ctx.r3.u32==0 && core::load(0x2400,4)==1);
    ctx={}; ctx.r3.u64=1; core::content_device_state(ctx); CHECK(ctx.r3.u32==0);
    ctx.r3.u64=2; core::content_device_state(ctx); CHECK(ctx.r3.u32==0x48f);
    ctx={}; ctx.r1.u64=0x1800; ctx.r7.u64=2; ctx.r8.u64=0x2410; ctx.r9.u64=0x2420;
    core::store(0x2410,0x10040001,4); core::store(0x2414,0x40080002,4); core::store(0x1854,0,4);
    core::user_profile_settings(ctx); CHECK(ctx.r3.u32==122 && core::load(0x2420,4)==96);
    ctx.r3.u64=0; ctx.r10.u64=0x2800; core::user_profile_settings(ctx); CHECK(ctx.r3.u32==(enabled ? 0u : 0x65bu));
    if (enabled) {
        CHECK(core::load(0x2800,4)==2 && core::load(0x2804,4)==0x2808);
        CHECK(core::load(0x2808,4)==1 && core::load(0x2808+24,1)==1 && core::load(0x2830+24,1)==4);
        CHECK(core::load(0x2830+32,4)==8 && core::load(0x2830+36,4)==0x2858);
        ctx.r3.u64=0; ctx.r4.u64=1; core::user_profile_settings(ctx); CHECK(ctx.r3.u32==0x65b);
        core::store(0x2430,0xe000c56ddffd8ea0ull,8);
        ctx.r3.u64=0; ctx.r5.u64=1; ctx.r6.u64=0x2430; core::user_profile_settings(ctx);
        CHECK(ctx.r3.u32==0 && core::load(0x2810,8)==0xe000c56ddffd8ea0ull);
        for (unsigned i=0;i<4;++i) core::store(0x2410+i*4,0x10000001+i,4);
        ctx={}; ctx.r1.u64=0x1800; ctx.r7.u64=4; ctx.r8.u64=0x2410; ctx.r9.u64=0x2420; ctx.r10.u64=0x2800;
        core::user_profile_settings(ctx); CHECK(ctx.r3.u32==122 && core::load(0x2420,4)==168);
        ctx.r3.u64=0; core::user_profile_settings(ctx); CHECK(ctx.r3.u32==0 && core::load(0x2800,4)==4);
    }
}

// XUserWriteAchievements / gamerscore setting / achievement enumerator through the real services, with the real
// XEX header and XDBF resource placed in the fake guest memory exactly where main.cpp puts them.
static void achievement_plumbing(GuestMemory& memory, const fs::path& directory) {
    std::ifstream header_in(directory/"xex_header.bin",std::ios::binary);
    const std::vector<uint8_t> header((std::istreambuf_iterator<char>(header_in)),{});
    const auto xdbf=core::ach::read_title_xdbf_from_directory(directory); CHECK(xdbf && !header.empty());
    memory.commit(0x90000000,0x20000); memory.write(0x90010000,header.data(),header.size());
    memory.commit(0x83E60000,0xC0000); memory.write(0x83E60000,xdbf->data(),xdbf->size());
    memory.commit(0x100000,0x40000);
    const auto write_list=[&](std::initializer_list<std::pair<uint32_t,uint32_t>> items) {
        core::store(0x5000,items.size(),4); core::store(0x5004,0x5010,4); uint32_t at=0x5010;
        for (const auto& [user,id]:items) { core::store(at,user,4); core::store(at+4,id,4); at+=8; }
        PPCContext ctx{}; ctx.r3.u64=0xfb; ctx.r4.u64=0xb0008; ctx.r6.u64=0x5000; ctx.r7.u64=8;
        core::message_start(ctx); CHECK(ctx.r3.u32==0);
    };
    write_list({{0,6},{0,11},{1,12},{0,999}});  // other user and unknown id are ignored
    write_list({{0,6}});                          // idempotent
    const auto file=core::ach::store_path(core::save_directory(),core::local_profile().xuid);
    core::ach::AchievementStore store(file); CHECK(store.load());
    const auto saved=store.snapshot(); CHECK(saved.size()==2 && saved.contains(6) && saved.contains(11));
    PPCContext ctx{}; ctx.r1.u64=0x1800; ctx.r7.u64=1; ctx.r8.u64=0x2410; ctx.r9.u64=0x2420; ctx.r10.u64=0x2800;
    core::store(0x2410,0x10040002,4); core::store(0x2420,0x100,4); core::store(0x1854,0,4);
    core::user_profile_settings(ctx); CHECK(ctx.r3.u32==0 && core::load(0x2800+8+32,4)==25);  // 10 + 15 gamerscore
    ctx={}; ctx.r4.u64=0; ctx.r6.u64=7; ctx.r8.u64=50; ctx.r9.u64=0x2900; ctx.r10.u64=0x2904;
    core::achievement_enumerator(ctx); CHECK(ctx.r3.u32==0);
    const uint32_t handle=uint32_t(core::load(0x2904,4)),bytes=uint32_t(core::load(0x2900,4)); CHECK(handle && bytes>=50*36 && bytes<=0x40000);
    ctx={}; ctx.r3.u64=handle; ctx.r5.u64=0x100000; ctx.r6.u64=bytes; ctx.r7.u64=0x2908;
    core::content_enumerate(ctx); CHECK(ctx.r3.u32==0 && core::load(0x2908,4)==50);
    CHECK(core::load(0x100000,4)==6 && (core::load(0x100000+32,4)&0x20000));
    CHECK(core::load(0x100000+4,4)==0x100000+36);  // label pointer is an absolute guest address inside the buffer
    ctx={}; ctx.r3.u64=handle; ctx.r5.u64=0x100000; ctx.r6.u64=bytes; ctx.r7.u64=0x2908;
    core::content_enumerate(ctx); CHECK(ctx.r3.u32==18);
    ctx={}; ctx.r3.u64=handle; core::file_close(ctx); CHECK(ctx.r3.u32==0);
    ctx={}; ctx.r3.u64=handle; core::file_close(ctx); CHECK(ctx.r3.u32==0xc0000008);
    ctx={}; ctx.r4.u64=1; ctx.r8.u64=5; ctx.r9.u64=0x2900; ctx.r10.u64=0x2904;  // user 1 is not signed in
    core::achievement_enumerator(ctx); CHECK(ctx.r3.u32==0x525);
    std::cout<<"ACH plumbing checks passed\n";
}
int main(int argc, char** argv) try {
    const bool private_image=argc==2 && std::string_view(argv[1])=="--private-image";
    CHECK(argc==1 || private_image);
    fs::path directory=CORE_ACH_IMAGE_DIR;
    if (const char* override_path=std::getenv("CORE_ACH_IMAGE_DIR")) directory=override_path;
    if (private_image && (directory.empty() || !fs::is_regular_file(directory/"image.bin") ||
        !fs::is_regular_file(directory/"image.tsv") || !fs::is_regular_file(directory/"xex_header.bin"))) {
        std::cout<<"SKIP achievement plumbing private image: set CORE_ACH_IMAGE_DIR to a prepared image directory\n"; return 77;
    }
    if (!private_image) test_avatar_imports();
    CHECK(core::make_local_profile("1","Player").xuid==0xe000c56ddffd8ea0ull);
    CHECK(!core::make_local_profile("0","").enabled && !core::make_local_profile("off","Player").enabled);
    CHECK(core::make_local_profile("1","").name=="Player" && core::make_local_profile("1","abcdefghijklmnop").name=="abcdefghijklmno");
    _putenv_s("CORE_SAVE_DIRECTORY","save-test-override");
    CHECK(core::save_directory()==core::executable_directory()/"save-test-override");
    const bool enabled=core::local_profile().enabled;
    GuestMemory memory; memory.commit(0x1000,0x9000); GuestThreadState state{}; state.memory=&memory; guest_thread=&state;
    const auto root=fs::current_path()/("save1-test-"+std::to_string(GetCurrentProcessId()));
    CHECK(fs::create_directory(root));
    struct Cleanup { fs::path p; ~Cleanup() { std::error_code error; fs::remove_all(p,error); } } cleanup{root};
    fs::create_directory(root/"assets"); std::ofstream(root/"assets"/"read.bin")<<"asset";
    _putenv_s("CORE_SAVE_DIRECTORY",(root/"save").string().c_str());
    core::GuestFiles files(root/"assets"); state.files=&files;
    if (private_image) {
        CHECK(enabled); achievement_plumbing(memory,directory); guest_thread=nullptr; return 0;
    }
    const uint8_t empty_content[0x134]{};
    string_at(memory,0x2600,"sav"); memory.write(0x2700,empty_content,sizeof(empty_content));
    core::store(0x2700,1,4); core::store(0x2704,1,4); string_at(memory,0x2808,"SfrAllData.sav");
    const char* title="Sonic Free Riders"; for (unsigned i=0;title[i];++i) core::store(0x2708+i*2,title[i],2);
    service_profile(memory,enabled);
    // Profile settings used this scratch area; restore the package filename.
    string_at(memory,0x2808,"SfrAllData.sav");
    if (!enabled) {
        CHECK(package(4)==0x525); PPCContext ctx{}; ctx.r3.u64=0xff; ctx.r1.u64=0x1800;
        bool rejected=false; try { core::content_create(ctx); } catch (const std::runtime_error&) { rejected=true; } CHECK(rejected);
        ctx={}; core::content_creator(ctx); CHECK(ctx.r3.u32==0x525);
        ctx.r3.u64=0xfe; rejected=false; try { core::content_creator(ctx); } catch (const std::runtime_error&) { rejected=true; } CHECK(rejected);
        ctx={}; ctx.r3.u64=0x2600; core::content_close(ctx); CHECK(ctx.r3.u32==2);
        core::zero(0x2900,0x1c); CHECK(package(4,0x2900)==997 && core::load(0x2900,4)==0x525);
        ctx={}; ctx.r7.u64=0x2900; core::content_creator(ctx); CHECK(ctx.r3.u32==997 && core::load(0x2900,4)==0x525);
        CHECK(!fs::exists(root/"save"));
        const auto handle=open(memory,"game:/read.bin",1,false); CHECK(handle==0x72000004);
        CHECK(transfer(handle,false,5,0)==0 && std::memcmp(memory.base()+0x3000,"asset",5)==0); close(handle);
        std::cout<<"SAVE1 profile off contracts passed\n"; return 0;
    }
    CHECK(package(3)==2 && package(5)==2 && package(1)==0 && core::load(0x2340,4)==1 && core::load(0x2344,4)==0);
    const auto host=root/"save"/"E000C56DDFFD8EA0"/"00000001"/"SfrAllData.sav";
    CHECK(contents(fs::path(host).concat(L".name")).substr(0,4)==std::string("S\0o\0",4));
    CHECK(files.content().resolve("\\??\\SaV:\\SfrAllData.sav")==host/"SfrAllData.sav");
    for (const auto& path:{"sav:/../escape","sav:/a:b","sav:/CON","sav:/a/../../x","sav:/a.","sav:/a//b"}) CHECK(files.content().resolve(path).empty());
    // A directory junction/symlink cannot turn a guest save path into a host write elsewhere.
    fs::create_directory(root/"outside");
    if (CreateSymbolicLinkW((host/"linked").c_str(),(root/"outside").c_str(),SYMBOLIC_LINK_FLAG_DIRECTORY|2)) CHECK(files.content().resolve("sav:/linked/escape").empty());
    auto handle=open(memory,"sav:/SfrAllData.sav",2); CHECK(handle>=0x72300004 && handle<0x72400000);
    string_at(memory,0x3000,"record"); CHECK(transfer(handle,true,6,0)==0);
    CHECK(!fs::exists(host/"SfrAllData.sav"));
    PPCContext ctx{}; ctx.r3.u64=handle; ctx.r4.u64=0x2310; core::file_flush(ctx); CHECK(ctx.r3.u32==0 && contents(host/"SfrAllData.sav")=="record");
    string_at(memory,0x3000,"new"); CHECK(transfer(handle,true,3,0)==0 && contents(host/"SfrAllData.sav")=="record");
    close(handle); CHECK(contents(host/"SfrAllData.sav")=="neword");
    ctx={}; ctx.r3.u64=handle; core::file_close(ctx); CHECK(ctx.r3.u32==0xc0000008);
    handle=open(memory,"sav:/sFrAlLdAtA.sav",1);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    // Only the reference backend tracks page versions; fast backends rely on OS write-watch for the same read.
    const auto watch=memory.watch(0x3000,4096);
#endif
    CHECK(transfer(handle,false,6,0)==0);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    CHECK(memory.written_since(watch));
#endif
    CHECK(std::memcmp(memory.base()+0x3000,"neword",6)==0);
    for (const auto kind:{4u,5u,14u,27u,34u}) {
        ctx={}; ctx.r3.u64=handle; ctx.r4.u64=0x2310; ctx.r5.u64=0x3100; ctx.r6.u64=56; ctx.r7.u64=kind;
        core::file_query(ctx); CHECK(ctx.r3.u32==(kind==27 ? 0xc000000du : 0u));
        if (kind==5) CHECK(core::load(0x3108,8)==6); if (kind==14) CHECK(core::load(0x3100,8)==6);
    }
    core::store(0x2500,2,8); ctx={}; ctx.r3.u64=handle; ctx.r4.u64=0x2310; ctx.r5.u64=0x2500; ctx.r6.u64=8; ctx.r7.u64=14;
    core::file_set_information(ctx); CHECK(ctx.r3.u32==0 && transfer(handle,false,2)==0 && std::memcmp(memory.base()+0x3000,"wo",2)==0);
    CHECK(transfer(handle,false,1,6)==0xc0000011); CHECK(transfer(handle,false,0,20)==0);
    ctx={}; ctx.r3.u64=attributes(memory,"sav:/SfrAllData.sav"); ctx.r4.u64=0x3100; core::file_query_full_attributes(ctx); CHECK(ctx.r3.u32==0 && core::load(0x3128,8)==6);
    core::store(0x2500,3,8); ctx={}; ctx.r3.u64=handle; ctx.r4.u64=0x2310; ctx.r5.u64=0x2500; ctx.r6.u64=8; ctx.r7.u64=20;
    core::file_set_information(ctx); CHECK(ctx.r3.u32==0); close(handle); CHECK(contents(host/"SfrAllData.sav")=="new");
    CHECK(package(3)==183); unmount(); CHECK(package(1)==183 && package(3)==0 && core::load(0x2340,4)==2);
    // Snapshot enumeration, BE content data and immediate XAM completion/event delivery.
    ctx={}; ctx.r4.u64=1; ctx.r5.u64=1; ctx.r7.u64=2; ctx.r8.u64=0x2340; ctx.r9.u64=0x2344;
    core::content_enumerator(ctx); CHECK(ctx.r3.u32==0 && core::load(0x2340,4)==2*0x134);
    const auto enumeration=uint32_t(core::load(0x2344,4)); CHECK(enumeration>=0x72400004);
    ctx={}; ctx.r3.u64=0x2330; core::event_create(ctx); CHECK(ctx.r3.u32==0); const auto event=uint32_t(core::load(0x2330,4));
    core::zero(0x2900,0x1c); core::store(0x290c,event,4);
    ctx={}; ctx.r3.u64=enumeration; ctx.r5.u64=0x3100; ctx.r6.u64=2*0x134; ctx.r7.u64=0x2340; ctx.r8.u64=0x2900;
    core::content_enumerate(ctx); CHECK(ctx.r3.u32==997 && core::load(0x2900,4)==0 && core::load(0x2904,4)==1 && core::load(0x2340,4)==1);
    CHECK(core::load(0x3100,4)==1 && core::load(0x3104,4)==1 && std::string(reinterpret_cast<char*>(memory.base()+0x3208))=="SfrAllData.sav");
    CHECK(WaitForSingleObject(core::retain_native_event(event).get(),0)==WAIT_OBJECT_0);
    ctx={}; ctx.r3.u64=enumeration; ctx.r5.u64=0x3100; ctx.r6.u64=0x134; ctx.r7.u64=0x2340;
    core::content_enumerate(ctx); CHECK(ctx.r3.u32==18 && core::load(0x2340,4)==0); close(enumeration);
    ctx={}; ctx.r3.u64=1; ctx.r4.u64=0x3100; core::content_device_data(ctx); CHECK(ctx.r3.u32==0 && core::load(0x3100,4)==1 && core::load(0x3104,4)==1);
    ctx={}; ctx.r5.u64=1; ctx.r6.u64=0x2340; ctx.r7.u64=0x2344; core::content_device_enumerator(ctx); CHECK(ctx.r3.u32==0);
    const auto devices=uint32_t(core::load(0x2344,4)); ctx={}; ctx.r3.u64=devices; ctx.r5.u64=0x3100; ctx.r6.u64=0x50; ctx.r7.u64=0x2340;
    core::content_enumerate(ctx); CHECK(ctx.r3.u32==0 && core::load(0x2340,4)==1); close(devices);
    ctx={}; ctx.r4.u64=0x2700; ctx.r5.u64=0x2340; ctx.r6.u64=0x2350; core::content_creator(ctx);
    CHECK(ctx.r3.u32==0 && core::load(0x2340,4)==1 && core::load(0x2350,8)==0xe000c56ddffd8ea0ull);
    handle=open(memory,"sav:/SfrAllData.sav",1,false); unmount(); CHECK(!files.content().claims("sav:/SfrAllData.sav"));
    CHECK(transfer(handle,false,3,0,event)==0 && std::memcmp(memory.base()+0x3000,"new",3)==0); close(handle); close(event);
    CHECK(package(4)==0 && core::load(0x2340,4)==2);
    for (uint32_t mode:{0u,4u,5u}) {
        handle=open(memory,"sav:/SfrAllData.sav",mode); CHECK(core::load(0x2314,4)==(mode==0 ? 0 : 3));
        close(handle); CHECK(contents(host/"SfrAllData.sav").empty());
    }
    // Open-existing has its own kernel ABI; read-only content cannot acquire write access.
    ctx={}; ctx.r3.u64=0x2300; ctx.r4.u64=0x80120089; ctx.r5.u64=attributes(memory,"sav:/SfrAllData.sav");
    ctx.r6.u64=0x2310; ctx.r7.u64=7; ctx.r8.u64=0x60; core::file_open_existing(ctx); CHECK(ctx.r3.u32==0);
    handle=uint32_t(core::load(0x2300,4)); CHECK(transfer(handle,true,1,0)==0xc0000022); close(handle);
    ctx={}; ctx.r3.u64=handle; ctx.r4.u64=0x2310; core::file_flush(ctx); CHECK(ctx.r3.u32==0xc0000008);
    for (uint32_t mode:{1u,2u,4u}) {
        ctx={}; ctx.r1.u64=0x1800; core::store(0x1854,0x60,4); ctx.r3.u64=0x2300; ctx.r4.u64=0xc0110083;
        ctx.r5.u64=attributes(memory,mode==2 ? "sav:/SfrAllData.sav" : "sav:/absent.bin");
        ctx.r6.u64=0x2310; ctx.r9.u64=7; ctx.r10.u64=mode; core::file_open(ctx);
        CHECK(ctx.r3.u32==(mode==2 ? 0xc0000035u : 0xc0000034u));
    }
    handle=open(memory,"sav:/delete.bin",3); string_at(memory,0x3000,"x"); CHECK(transfer(handle,true,1,0)==0);
    core::store(0x2500,1,1); ctx={}; ctx.r3.u64=handle; ctx.r4.u64=0x2310; ctx.r5.u64=0x2500; ctx.r6.u64=1; ctx.r7.u64=13;
    core::file_set_information(ctx); CHECK(ctx.r3.u32==0); close(handle); CHECK(!fs::exists(host/"delete.bin"));
    // Abandoning an unflushed transaction leaves the committed generation intact.
    {
        core::ContentFiles abandoned(memory,root/"save"); CHECK(abandoned.create(core::local_profile().xuid,0x2600,0x2700,3,0,0)==0);
        ctx={}; ctx.r3.u64=0x2300; ctx.r4.u64=0xc0110083; ctx.r6.u64=0x2310; ctx.r9.u64=7; ctx.r10.u64=5;
        abandoned.open(ctx,"sav:/SfrAllData.sav",0x60); CHECK(ctx.r3.u32==0);
        const auto pending=uint32_t(core::load(0x2300,4)); string_at(memory,0x3000,"unfinished");
        ctx={}; ctx.r3.u64=pending; ctx.r7.u64=0x2310; ctx.r8.u64=0x3000; ctx.r9.u64=10;
        abandoned.transfer(ctx,true); CHECK(ctx.r3.u32==0);
    }
    CHECK(contents(host/"SfrAllData.sav").empty());
    // A fresh session opens an existing upstream-layout package without touching game assets.
    {
        core::GuestFiles reopened(root/"assets"); state.files=&reopened;
        CHECK(package(3)==0); handle=open(memory,"sav:/friend.bin",3);
        string_at(memory,0x3000,"persisted"); CHECK(transfer(handle,true,9,UINT64_MAX)==0); close(handle);
        handle=open(memory,"sav:/friend.bin",1,false); CHECK(transfer(handle,false,9,0)==0);
        CHECK(std::memcmp(memory.base()+0x3000,"persisted",9)==0); close(handle);
        // Overwrite must preserve the old generation if a host reader prevents replacement.
        handle=open(memory,"sav:/friend.bin",4); string_at(memory,0x3000,"updated"); CHECK(transfer(handle,true,7,0)==0);
        const auto blocker=CreateFileW((host/"friend.bin").c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
            nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr); CHECK(blocker!=INVALID_HANDLE_VALUE);
        ctx={}; ctx.r3.u64=handle; core::file_close(ctx); const auto blocked=ctx.r3.u32;
        CHECK(CloseHandle(blocker)); CHECK(blocked==0xc0000022 || blocked==0xc0000043);
        CHECK(contents(host/"friend.bin")=="persisted");
        CHECK(transfer(handle,false,7,0)==0 && std::memcmp(memory.base()+0x3000,"updated",7)==0);
        close(handle); CHECK(contents(host/"friend.bin")=="updated");
        ctx={}; ctx.r3.u64=handle; core::file_close(ctx); CHECK(ctx.r3.u32==0xc0000008);
        handle=open(memory,"sav:/friend.bin",1,false); CHECK(transfer(handle,false,7,0)==0);
        CHECK(std::memcmp(memory.base()+0x3000,"updated",7)==0); close(handle);
        ctx={}; ctx.r3.u64=attributes(memory,"sav:/friend.bin"); core::file_delete(ctx); CHECK(ctx.r3.u32==0 && !fs::exists(host/"friend.bin"));
        unmount(); state.files=&files;
    }
    CHECK(contents(root/"assets"/"read.bin")=="asset");
    std::exception_ptr failures[2]; std::thread workers[2];
    for (unsigned i=0;i<2;++i) workers[i]=std::thread([&,i] {
        GuestThreadState worker{}; worker.memory=&memory; worker.files=&files; guest_thread=&worker;
        try {
            const uint32_t output=0x4000+i*0x1000,buffer=0x6000+i*0x1000;
            PPCContext call{}; call.r3.u64=output; call.r4.u64=0xc0110083; call.r6.u64=output+16; call.r9.u64=7; call.r10.u64=3;
            files.content().open(call,"sav:/worker"+std::to_string(i)+".bin",0x60); CHECK(call.r3.u32==0);
            const auto h=uint32_t(core::load(output,4)); memory.write(buffer,"thread",6);
            call={}; call.r3.u64=h; call.r7.u64=output+16; call.r8.u64=buffer; call.r9.u64=6;
            core::file_write(call); CHECK(call.r3.u32==0); close(h);
        } catch (...) { failures[i]=std::current_exception(); }
        guest_thread=nullptr;
    });
    for (auto& worker:workers) worker.join();
    for (const auto& failure:failures) if (failure) std::rethrow_exception(failure);
    for (unsigned i=0;i<2;++i) CHECK(contents(host/("worker"+std::to_string(i)+".bin"))=="thread");
    unmount(); CHECK(package(2)==0 && core::load(0x2340,4)==1); unmount(); CHECK(package(5)==0); unmount();
    guest_thread=nullptr; std::cout<<"SAVE1 content/profile checks passed\n";
} catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
