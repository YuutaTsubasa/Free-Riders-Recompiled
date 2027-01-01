// SPDX-License-Identifier: GPL-3.0-or-later
#include "diagnostics.h"
// Observable import contracts adapted from Free-Riders-Recompiled fcf9b77 (GPL-3.0).
#include "runtime.h"
#include "guest_files.h"
#include "guest_services.h"
#include "guest_threads.h"
#include "guest_audio.h"
#include "guest_xma.h"
#include "local_profile.h"
#include "logic_rate.h"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <string>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <Windows.h>
#include <array>
#include <bit>
#include <chrono>
#include <cstdlib>

namespace core {
using ImportFunction = void (*)(PPCContext&);
struct ImportEntry {
    const char* module;
    uint32_t ordinal;
    const char* name;
    ImportFunction host;
    std::atomic<bool> logged{false};
    bool session=false;
#ifdef CORE_IMPORT_METRICS
    std::atomic<uint64_t> calls{0};
#endif
};
static ImportEntry imports[] = {
#include "import_entries.inc"
};
static void process_type(PPCContext& ctx) { ctx.r3.u64 = 1; }
// Upstream diagnostic_main.cpp: no USB HID keyboard/chatpad in this headless profile.
static void hid_keys(PPCContext& ctx) { ctx.r3.u64=0xc000009d; }
// These only defer kernel APCs; no guest APC delivery exists, and the ABI is void.
static void critical_region(PPCContext&) {}
// No kernel-initiated title shutdown is delivered; registration has a void ABI.
static void title_terminate_notification(PPCContext&) {}
#include "avatar_imports.inc"
static void audio_speaker(PPCContext& ctx) {
    const uint32_t output=ctx.r3.u32;
    if (!output || !guest_thread->memory->is_committed(output,4)) throw std::runtime_error("invalid audio speaker output");
    store(output,0x00010001,4); ctx.r3.u64=0;
}
static void keystroke(PPCContext& ctx) {
    const uint32_t flags=ctx.r4.u32;
    ctx.r3.u64=(!(flags&0xff) || (flags&1)) ? 0x10d2 : 0x48f;
}
// Upstream diagnostic_main.cpp: no installed title-update/content packages.
static void content_open(PPCContext& ctx) {
    if (ctx.r9.u32) throw std::runtime_error("asynchronous content package open is unsupported");
    ctx.r3.u64=2;
}
// Pinned upstream optional_import_policy.cpp deliberately exposes ETX as unavailable (GPL-3.0).
static void etx_unavailable(PPCContext& ctx) { ctx.r3.u64=0xc0000002; }
static void header_field(PPCContext& ctx) {
    const uint32_t header=ctx.r3.u32,key=ctx.r4.u32;
    if (header!=0x90010000 || load(header,4)!=0x58455832) throw std::runtime_error("invalid XEX header lookup");
    const uint32_t count=uint32_t(load(header+20,4));
    if (count>256) throw std::runtime_error("invalid XEX optional header count");
    ctx.r3.u64=0;
    for (uint32_t n=0;n<count;++n) {
        const uint32_t entry=header+24+n*8;
        if (load(entry,4)!=key) continue;
        const uint32_t value=uint32_t(load(entry+4,4));
        if ((key&255)==0) ctx.r3.u64=value;
        else if ((key&255)==1) ctx.r3.u64=entry+4;
        else {
            if (value>0x5000-4) throw std::runtime_error("XEX optional header offset outside header");
            ctx.r3.u64=header+value;
        }
        return;
    }
}
struct CriticalSection { std::recursive_mutex mutex; GuestThreadState* owner=nullptr; uint32_t recursion=0; };
static std::mutex sections_mutex;
static std::unordered_map<uint32_t,std::shared_ptr<CriticalSection>> sections;
static std::shared_ptr<CriticalSection> section_at(uint32_t address) {
    if (!address || address%4) throw std::runtime_error("invalid critical section address");
    if (!guest_thread->memory->is_committed(address,28)) throw std::runtime_error("unmapped critical section");
    std::lock_guard lock(sections_mutex);
    auto found=sections.find(address);
    if (found==sections.end()) {
        if (!guest_thread->memory->is_committed(address,28) || load(address,1)!=1 || load(address+4,4)!=0 ||
            load(address+16,4)!=0xffffffff || load(address+20,4)!=0 || load(address+24,4)!=0)
            throw std::runtime_error("invalid static critical section");
        found=sections.emplace(address,std::make_shared<CriticalSection>()).first;
    }
    return found->second;
}
static void initialize_section(PPCContext& ctx) {
    const uint32_t address=ctx.r3.u32;
    if (!address || address%4) throw std::runtime_error("invalid critical section address");
    if (!guest_thread->memory->is_committed(address,28)) throw std::runtime_error("unmapped critical section");
    std::lock_guard lock(sections_mutex);
    const auto found=sections.find(address);
    if (found!=sections.end() && found->second.use_count()!=1)
        throw std::runtime_error("cannot initialize a critical section with active operations");
    auto section=found==sections.end() ? std::make_shared<CriticalSection>() : found->second;
    std::unique_lock idle(section->mutex,std::try_to_lock);
    if (!idle.owns_lock() || section->recursion)
        throw std::runtime_error("cannot initialize an owned critical section");
    // Guest layout ported from the reference critical_section.cpp (GPL-3.0).
    store(address,1,1); store(address+1,0,1); store(address+4,0,4);
    store(address+16,0xffffffff,4); store(address+20,0,4); store(address+24,0,4);
    if (found==sections.end()) sections.emplace(address,std::move(section));
}
static void initialize_section_spin(PPCContext& ctx) {
    const uint32_t spin=ctx.r4.u32;
    if (spin>0xffffff00) throw std::runtime_error("critical section spin count overflow");
    initialize_section(ctx);
    store(ctx.r3.u32+1,std::min<uint32_t>((spin+255)>>8,255),1);
    ctx.r3.u64=0;
}
static void enter_section(PPCContext& ctx) {
    auto section=section_at(ctx.r3.u32);
    section->mutex.lock();
    if (section->recursion==0x7fffffff) { section->mutex.unlock(); throw std::runtime_error("critical section recursion overflow"); }
    section->owner=guest_thread; ++section->recursion;
    store(ctx.r3.u32+16,section->recursion-1,4); store(ctx.r3.u32+20,section->recursion,4);
    store(ctx.r3.u32+24,guest_thread->thread_object,4);
}
static void leave_section(PPCContext& ctx) {
    auto section=section_at(ctx.r3.u32);
    std::unique_lock lock(section->mutex,std::try_to_lock);
    // The owner holds the per-section mutex while checking and updating this state.
    if (!lock.owns_lock() || section->owner!=guest_thread || !section->recursion)
        throw std::runtime_error("critical section is not owned by this thread");
    --section->recursion;
    store(ctx.r3.u32+16,section->recursion-1,4); store(ctx.r3.u32+20,section->recursion,4);
    if (!section->recursion) { section->owner=nullptr; store(ctx.r3.u32+24,0,4); }
    section->mutex.unlock();
}
static void terminate(PPCContext&) { throw std::runtime_error("guest requested title termination"); }
static void performance_frequency(PPCContext& ctx) { ctx.r3.u64=49875000; }
uint64_t guest_system_time() {
    static const auto epoch=[] {
        FILETIME time{}; GetSystemTimeAsFileTime(&time);
        return std::pair((uint64_t(time.dwHighDateTime)<<32)|time.dwLowDateTime,std::chrono::steady_clock::now());
    }();
    const auto elapsed=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-epoch.second).count()/100;
    return epoch.first+elapsed;
}
static void query_time(PPCContext& ctx) {
    if (!ctx.r3.u32 || !guest_thread->memory->is_committed(ctx.r3.u32,8)) throw std::runtime_error("invalid system time output");
    store(ctx.r3.u32,guest_system_time(),8);
}
static std::mutex tls_mutex;
static std::array<bool,64> tls_slots{};
static void tls_allocate(PPCContext& ctx) {
    std::lock_guard lock(tls_mutex);
    for (unsigned i=0;i<tls_slots.size();++i) if (!tls_slots[i]) { tls_slots[i]=true; ctx.r3.u64=i; return; }
    ctx.r3.u64=0xffffffff;
}
static bool valid_tls(uint32_t slot) {
    std::lock_guard lock(tls_mutex);
    return slot<tls_slots.size() && tls_slots[slot] && guest_thread->tls_bank;
}
static void tls_set(PPCContext& ctx) {
    if (!valid_tls(ctx.r3.u32)) { ctx.r3.u64=0; return; }
    store(guest_thread->tls_bank+ctx.r3.u32*4,ctx.r4.u32,4); ctx.r3.u64=1;
}
static void tls_get(PPCContext& ctx) { ctx.r3.u64=valid_tls(ctx.r3.u32) ? load(guest_thread->tls_bank+ctx.r3.u32*4,4) : 0; }
static void check_privilege(PPCContext& ctx) {
    const uint32_t privilege=ctx.r3.u32;
    if (privilege>=32) { ctx.r3.u64=0; return; }
    PPCContext query{}; query.r3.u64=0x90010000; query.r4.u64=0x30000;
    header_field(query); ctx.r3.u64=(query.r3.u32>>privilege)&1;
}
static void allocate_virtual(PPCContext& ctx) {
    const uint32_t base_pointer=ctx.r3.u32,size_pointer=ctx.r4.u32,type=ctx.r5.u32;
    auto& memory=*guest_thread->memory;
    ctx.r3.u64=0xC000000D;
    if (!base_pointer || !size_pointer || base_pointer%4 || size_pointer%4 ||
        (uint64_t(base_pointer)<uint64_t(size_pointer)+4 && uint64_t(size_pointer)<uint64_t(base_pointer)+4) ||
        !memory.is_committed(base_pointer,4) || !memory.is_committed(size_pointer,4)) return;
    const uint32_t requested=uint32_t(load(base_pointer,4)),length=uint32_t(load(size_pointer,4));
    core::diagnostic_log("BOOT allocation requested=0x%08X length=0x%X type=0x%08X protect=0x%X debug=0x%X\n",requested,length,type,ctx.r6.u32,ctx.r7.u32);
    if (!length || length>0x7fffffff || uint64_t(requested)+length>GuestMemory::size) return;
    // Port the reference flags/layout; fixed new reservations, top-down and protection changes remain unimplemented.
    if (!(type&0x3000) || (type&~0x60803000u) || ctx.r6.u32!=4 || ctx.r7.u32 || (requested && (type&0x2000))) {
        ctx.r3.u64=0xC0000002; return;
    }
    const bool large=requested ? requested>=0x40000000 && requested<0x50000000 : (type&0x20000000)!=0;
    const uint64_t alignment=large ? 65536 : 4096;
    try {
        uint32_t address=requested;
        if (address) {
            if (!memory.commit_virtual(address,length)) { ctx.r3.u64=0xC0000017; return; }
        } else address=memory.allocate_virtual(length,large,(type&0x1000)!=0);
        store(base_pointer,address,4);
        store(size_pointer,(uint64_t(length)+alignment-1)&~(alignment-1),4);
        ctx.r3.u64=0;
    } catch (const std::bad_alloc&) { ctx.r3.u64=0xC0000017; }
}
// Adapted from upstream virtual_memory.cpp, VirtualMemory::free (GPL-3.0).
static void free_virtual(PPCContext& ctx) {
    const uint32_t base_pointer=ctx.r3.u32,size_pointer=ctx.r4.u32,type=ctx.r5.u32;
    auto& memory=*guest_thread->memory;
    ctx.r3.u64=0xC000000D;
    if (!base_pointer || !size_pointer || base_pointer%4 || size_pointer%4 ||
        (uint64_t(base_pointer)<uint64_t(size_pointer)+4 && uint64_t(size_pointer)<uint64_t(base_pointer)+4) ||
        !memory.is_committed(base_pointer,4) || !memory.is_committed(size_pointer,4)) return;
    const uint32_t address=uint32_t(load(base_pointer,4)),length=uint32_t(load(size_pointer,4));
    if (!address) { ctx.r3.u64=0xC00000A0; return; }
    if (ctx.r6.u32 || (type!=0x4000 && type!=0x8000)) throw std::runtime_error("unsupported virtual free type/debug flags");
    const bool release=type==0x8000;
    if (release && length) throw std::runtime_error("nonzero whole-reservation release size");
    if (!release && (!length || uint64_t(address)+length>GuestMemory::size)) return;
    const bool large=address>=0x40000000 && address<0x50000000;
    if (!large && (address<0x10000000 || address>=0x20000000)) return;
    const uint32_t alignment=large ? 65536 : 4096;
    if (address%alignment) throw std::runtime_error("unaligned virtual decommit");
    const uint64_t rounded=release ? memory.virtual_region_size(address) :
        (uint64_t(length)+alignment-1)&~(uint64_t(alignment)-1);
    if (!rounded) { ctx.r3.u64=0xC0000001; return; }
    if (uint64_t(address)+rounded>(large ? 0x50000000 : 0x20000000)) { ctx.r3.u64=0xC0000001; return; }
    for (uint32_t output:{base_pointer,size_pointer})
        if (uint64_t(output)<uint64_t(address)+rounded && uint64_t(address)<uint64_t(output)+4) return;
    if (!memory.decommit_virtual(address,uint32_t(rounded),release)) { ctx.r3.u64=0xC0000001; return; }
    store(base_pointer,address,4); store(size_pointer,rounded,4); ctx.r3.u64=0;
}
static void allocate_physical(PPCContext& ctx) {
    const uint32_t flags=ctx.r3.u32,length=ctx.r4.u32,protect=ctx.r5.u32,alignment=ctx.r8.u32;
    const uint32_t minimum=ctx.r6.u32,maximum=ctx.r7.u32;
    core::diagnostic_log("BOOT physical-request flags=0x%X bytes=%u protect=0x%X min=0x%X max=0x%X alignment=%u\n",
        flags,length,protect,minimum,maximum,alignment);
    ctx.r3.u64=0;
    // shortcut: cache modifiers use CPU backing only; map GPU cache policies when a renderer is added.
    if (flags || !length || (protect!=4 && protect!=0x404 && protect!=0x204) || minimum || maximum!=0xffffffff ||
        (alignment && (alignment&(alignment-1)))) return;
    try {
        ctx.r3.u64=guest_thread->memory->allocate_physical(length,std::max<uint32_t>(alignment,GuestMemory::page_size),protect);
        core::diagnostic_log("BOOT physical-allocation bytes=%u address=0x%08X\n",length,ctx.r3.u32);
    } catch (const std::bad_alloc&) { ctx.r3.u64=0; }
}
// Exact-base release/query contract from upstream fcf9b77 physical_memory.cpp (GPL-3.0).
static void free_physical(PPCContext& ctx) {
    if (!guest_thread->memory->free_physical(ctx.r4.u32))
        throw std::runtime_error("physical free requires a live allocation base");
    ctx.r3.u64=0;
}
static void query_allocation_size(PPCContext& ctx) {
    ctx.r3.u64=guest_thread->memory->physical_allocation_size(ctx.r3.u32);
}
// XMA stage A: telemetry plus graceful failure; CORE_XMA_STUB=0 restores "unimplemented".
static void xma_require(const char* name) {
    if (!xma_stub_enabled()) throw std::runtime_error(std::string("unimplemented import: ")+name);
}
static void xma_create(PPCContext& ctx) {
    xma_require("__imp__XMACreateContext");
    ctx.r3.u64=xma_create_context(ctx.r3.u32,uint32_t(ctx.lr)-4);
}
static void xma_release(PPCContext& ctx) {
    xma_require("__imp__XMAReleaseContext");
    xma_release_context(ctx.r3.u32,uint32_t(ctx.lr)-4);
}
static void mm_physical_address(PPCContext& ctx) {
    xma_require("__imp__MmGetPhysicalAddress");
    ctx.r3.u64=xma_mm_get_physical_address(ctx.r3.u32,uint32_t(ctx.lr)-4);
}
static void mm_map_io(PPCContext& ctx) {
    xma_require("__imp__MmMapIoSpace");
    ctx.r3.u64=xma_mm_map_io_space(ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,uint32_t(ctx.lr)-4);
}
// Query layouts and native XAM behavior ported from upstream fcf9b77 (GPL-3.0).
static bool output_buffer(uint32_t address, uint32_t size) {
    return address && guest_thread->memory->is_committed(address,size);
}
static std::string guest_string(uint32_t address) {
    std::string result;
    for (unsigned i=0;i<260;++i) {
        if (uint64_t(address)+i>=GuestMemory::size || !output_buffer(address+i,1))
            throw std::runtime_error("invalid guest string");
        const char c=char(load(address+i,1));
        if (!c) return result;
        result+=c;
    }
    throw std::runtime_error("unterminated guest string");
}
static void audio_volume(PPCContext& ctx) {
    if (!output_buffer(ctx.r4.u32,4)) throw std::runtime_error("invalid audio volume output");
    store(ctx.r4.u32,0x3f800000,4); ctx.r3.u64=0;
}
static void delay_execution(PPCContext& ctx) {
    if (guest_thread->reservation.valid || ctx.r3.u32>1 || ctx.r4.u32 || !output_buffer(ctx.r5.u32,8))
        throw std::runtime_error("unsupported relative thread delay profile");
    const uint64_t bits=load(ctx.r5.u32,8);
    if (bits && !(bits>>63)) throw std::runtime_error("absolute thread delay is unsupported");
    const uint64_t ticks=uint64_t(0)-bits;
    // Even a zero delay gives up a host time slice; there are no yield-poll loops.
    uint64_t remaining=std::max<uint64_t>(1,ticks/10000+(ticks%10000!=0));
    while (remaining) {
        const auto chunk=DWORD(std::min<uint64_t>(remaining,INFINITE-1));
        SleepEx(chunk,FALSE); remaining-=chunk;
    }
    ctx.r3.u64=0;
}
// printf family, ported from upstream guest_printf.cpp / diagnostic_main.cpp (GPL-3.0): %d %i %u %x %X %o %c %s %p
// %f %F %e %E %g %G %% with flags, width, precision ('*' too) and h, hh, l, ll, I64, z. Integers, pointers and
// doubles each take one 64-bit slot: r3..r10, then the caller's parameter area at sp+0x54; a va_list is consecutive
// 8-byte slots.
static std::string printf_string(uint32_t address, int64_t limit) {
    if (!address) return "(null)";
    std::string text;
    for (uint64_t i=0;limit<0 || int64_t(i)<limit;++i) {
        if (i>=0x100000 || uint64_t(address)+i>=GuestMemory::size || !output_buffer(uint32_t(address+i),1))
            throw std::runtime_error("invalid printf string");
        const char c=char(load(uint32_t(address+i),1));
        if (!c) break;
        text+=c;
    }
    return text;
}
template<class Next> static std::string guest_format(uint32_t format, Next&& next) {
    const std::string pattern=printf_string(format,-1);
    std::string out;
    for (size_t i=0;i<pattern.size();++i) {
        if (pattern[i]!='%') { out+=pattern[i]; continue; }
        std::string spec="%";
        size_t j=i+1;
        while (j<pattern.size() && std::string_view("-+ #0").find(pattern[j])!=std::string_view::npos) spec+=pattern[j++];
        const auto number=[&] {
            if (j<pattern.size() && pattern[j]=='*') { spec+=std::to_string(int32_t(next())); ++j; return; }
            while (j<pattern.size() && pattern[j]>='0' && pattern[j]<='9') spec+=pattern[j++];
        };
        number();
        if (j<pattern.size() && pattern[j]=='.') { spec+=pattern[j++]; number(); }
        int size=32;
        if (pattern.compare(j,3,"I64")==0) { size=64; j+=3; }
        else if (pattern.compare(j,2,"ll")==0) { size=64; j+=2; }
        else if (pattern.compare(j,2,"hh")==0) { size=8; j+=2; }
        else if (j<pattern.size() && pattern[j]=='h') { size=16; ++j; }
        else if (j<pattern.size() && (pattern[j]=='l' || pattern[j]=='z')) ++j;
        if (j>=pattern.size()) throw std::runtime_error("truncated printf conversion");
        const char conversion=pattern[j];
        char buffer[512];
        switch (conversion) {
        case '%': out+='%'; break;
        case 'd': case 'i': {
            const uint64_t raw=next();
            const int64_t value=size==64 ? int64_t(raw) : size==16 ? int16_t(raw) : size==8 ? int8_t(raw) : int32_t(raw);
            std::snprintf(buffer,sizeof buffer,(spec+"lld").c_str(),static_cast<long long>(value)); out+=buffer; break;
        }
        case 'u': case 'x': case 'X': case 'o': {
            const uint64_t raw=next();
            const uint64_t value=size==64 ? raw : size==16 ? uint16_t(raw) : size==8 ? uint8_t(raw) : uint32_t(raw);
            std::snprintf(buffer,sizeof buffer,(spec+"ll"+conversion).c_str(),static_cast<unsigned long long>(value));
            out+=buffer; break;
        }
        case 'p': std::snprintf(buffer,sizeof buffer,"%08X",uint32_t(next())); out+=buffer; break;
        case 'c': std::snprintf(buffer,sizeof buffer,(spec+'c').c_str(),char(next())); out+=buffer; break;
        case 's': {
            const auto dot=spec.find('.');
            const int64_t limit=dot==std::string::npos ? -1 : std::stoll("0"+spec.substr(dot+1));
            const std::string text=printf_string(uint32_t(next()),limit);
            std::snprintf(buffer,sizeof buffer,(spec+'s').c_str(),text.c_str());
            out+=text.size()<sizeof buffer/2 ? std::string(buffer) : text; break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
            std::snprintf(buffer,sizeof buffer,(spec+conversion).c_str(),std::bit_cast<double>(next())); out+=buffer; break;
        default: throw std::runtime_error(std::string("unsupported printf conversion %")+conversion);
        }
        i=j;
    }
    return out;
}
template<bool limited, bool list> static void format_printf(PPCContext& ctx) {
    const uint32_t output=ctx.r3.u32, count=limited ? ctx.r4.u32 : 0, format=limited ? ctx.r5.u32 : ctx.r4.u32;
    const uint32_t va=list ? (limited ? ctx.r6.u32 : ctx.r5.u32) : 0;
    const uint64_t registers[]{ctx.r3.u64,ctx.r4.u64,ctx.r5.u64,ctx.r6.u64,ctx.r7.u64,ctx.r8.u64,ctx.r9.u64,ctx.r10.u64};
    const uint32_t first=limited ? 3 : 2;
    uint32_t index=first;
    const auto slot=[](uint64_t address) {
        if (address>UINT32_MAX-7 || !output_buffer(uint32_t(address),8)) throw std::runtime_error("invalid printf argument slot");
        return load(uint32_t(address),8);
    };
    const auto next=[&]() -> uint64_t {
        const uint32_t i=index++;
        if (list) return slot(uint64_t(va)+uint64_t(i-first)*8);
        return i<8 ? registers[i] : slot(uint64_t(ctx.r1.u32)+0x54+uint64_t(i-8)*8);
    };
    const std::string text=guest_format(format,next);
    // MSVCRT: the bounded forms add a terminator only when it fits and return -1 when truncated.
    const auto copied=uint32_t(limited ? std::min<size_t>(text.size(),count) : text.size());
    const bool terminate=!limited || text.size()<count;
    if ((copied || terminate) && !output_buffer(output,copied+uint32_t(terminate)))
        throw std::runtime_error("invalid printf output span");
    if (copied) guest_thread->memory->write(output,text.data(),copied);
    if (terminate) store(output+copied,0,1);
    ctx.r3.s64=!limited || text.size()<=count ? int64_t(text.size()) : -1;
}
static void query_statistics(PPCContext& ctx) {
    const uint32_t output=ctx.r3.u32;
    ctx.r3.u64=0xC000000D;
    if (!output_buffer(output,4)) return;
    if (load(output,4)!=104) { ctx.r3.u64=0xC0000023; return; }
    if (!output_buffer(output,104)) return;
    auto& memory=*guest_thread->memory;
    const auto image=memory.committed_bytes(PPC_IMAGE_BASE,PPC_IMAGE_SIZE);
    const auto stack=memory.committed_bytes(0x71000000,0x100000);
    const auto tls=memory.committed_bytes(0x70000000,0x20000);
    const auto arena=memory.committed_bytes(0x10000000,0x10000000)+memory.committed_bytes(0x40000000,0x10000000);
    const auto physical=memory.committed_bytes(0xE0000000,0x1FD00000);
    const auto reserved=memory.reserved_virtual_bytes();
    const auto total=memory.committed_bytes(0,GuestMemory::size);
    constexpr uint64_t budget=0x20000000;
    if (total>budget) throw std::runtime_error("guest exceeds memory statistics budget");
    std::array<uint32_t,26> words{};
    words[0]=104; words[1]=budget/4096;
    words[2]=uint32_t((total-image-stack-tls-arena-physical)/4096);
    words[3]=uint32_t((budget-total)/4096); words[4]=0x20000000;
    words[5]=uint32_t(reserved); words[6]=uint32_t(physical/4096);
    words[8]=uint32_t(stack/4096); words[9]=uint32_t(image/4096); words[11]=uint32_t((arena+tls)/4096);
    words[25]=words[1]-1;
    for (unsigned i=0;i<words.size();++i) store(output+i*4,words[i],4);
    ctx.r3.u64=0;
}
static void video_mode(PPCContext& ctx) {
    const uint32_t output=ctx.r3.u32;
    if (!output_buffer(output,48)) throw std::runtime_error("invalid video mode output");
    // Headless reference profile: 720p progressive, 60 Hz (same query layout as upstream).
    const std::array<uint32_t,12> words{1280,720,0,1,1,0x42700000,1,0x4a,1,0,0,0};
    for (unsigned i=0;i<words.size();++i) store(output+i*4,words[i],4);
}
static constexpr uint32_t xam_handle=0x71500000;
static unsigned xam_loads=0;
static bool xam_queried=false;
static std::mutex modules_mutex;
static void load_image(PPCContext& ctx) {
    std::lock_guard lock(modules_mutex);
    if (guest_string(ctx.r3.u32)!="xam.xex" || ctx.r4.u32!=9 || ctx.r5.u32 || !output_buffer(ctx.r6.u32,4))
        throw std::runtime_error("unsupported native module request");
    if (xam_loads==65535) throw std::runtime_error("native module reference overflow");
    store(ctx.r6.u32,xam_handle,4); ++xam_loads; ctx.r3.u64=0;
}
static void get_procedure(PPCContext& ctx) {
    std::lock_guard lock(modules_mutex);
    if (ctx.r3.u32!=xam_handle || (!xam_loads && !xam_queried) || !output_buffer(ctx.r5.u32,4))
        throw std::runtime_error("invalid native export request");
    switch (ctx.r4.u32) {
    case 0xaff: case 0xb00: case 0xb0b: case 0xb10: case 0x305: case 0x30b: case 0x24: case 0x48c: break;
    default: throw std::runtime_error("unsupported native export");
    }
    store(ctx.r5.u32,0,4); ctx.r3.u64=0xC0000263;
}
static void unload_image(PPCContext& ctx) {
    std::lock_guard lock(modules_mutex);
    if (ctx.r3.u32!=xam_handle || !xam_loads) throw std::runtime_error("invalid module unload");
    ctx.r3.u64=0; // XAM remains resident, as in upstream.
}
static void status_to_dos(PPCContext& ctx) {
    const uint32_t status=ctx.r3.u32;
    if (status==0xC0000263) ctx.r3.u64=127;
    else if (status==0x103) ctx.r3.u64=997;
    else {
        using Convert=ULONG (WINAPI*)(LONG);
        static const auto convert=reinterpret_cast<Convert>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),"RtlNtStatusToDosError"));
        if (!convert) throw std::runtime_error("native NT status converter unavailable");
        ctx.r3.u64=convert(LONG(status));
    }
}
static std::array<ImportEntry*,4096> kernel_ordinals{}, xam_ordinals{};
#ifdef CORE_IMPORT_METRICS
static std::chrono::steady_clock::time_point imports_begin;
#endif
void report_imports() {
    report_xma();
#ifdef CORE_IMPORT_METRICS
    const double seconds=std::chrono::duration<double>(std::chrono::steady_clock::now()-imports_begin).count();
    for (const auto& entry:imports) {
        const auto count=entry.calls.load(std::memory_order_relaxed);
        if (count) core::diagnostic_log("IMPORT_COUNT name=%s count=%llu seconds=%.6f per_second=%.6f\n",
            entry.name,count,seconds,double(count)/seconds);
    }
#endif
}
static void query_protection(PPCContext& ctx) { ctx.r3.u64=guest_thread->memory->protection(ctx.r3.u32); }
// Current-module and resource lookup ABI from upstream xex_module.cpp (GPL-3.0).
static void module_handle(PPCContext& ctx) {
    std::lock_guard lock(modules_mutex);
    if (!output_buffer(ctx.r4.u32,4) || ctx.r4.u32%4) throw std::runtime_error("invalid module handle output");
    uint32_t handle=0x90001000;
    if (ctx.r3.u32) {
        if (guest_string(ctx.r3.u32)!="xam.xex") throw std::runtime_error("unknown native module name");
        handle=xam_handle;
        xam_queried=true;
    }
    store(ctx.r4.u32,handle,4); ctx.r3.u64=0;
}
static void module_section(PPCContext& ctx) {
    if (ctx.r3.u32!=0x90001000) { ctx.r3.u64=0xc0000008; return; }
    const auto name=guest_string(ctx.r4.u32);
    const uint32_t data=ctx.r5.u32, size=ctx.r6.u32;
    PPCContext query{}; query.r3.u64=0x90010000; query.r4.u64=0x2ff; header_field(query);
    const uint32_t table=query.r3.u32;
    ctx.r3.u64=0xc0000225;
    if (!table) return;
    const auto bytes=uint32_t(load(table,4));
    if (bytes<4 || (bytes-4)%16 || table<0x90010000 || uint64_t(table)+bytes>0x90015000 || !output_buffer(table,bytes))
        throw std::runtime_error("invalid XEX resource table");
    for (uint32_t at=table+4;at<table+bytes;at+=16) {
        std::string resource;
        for (unsigned i=0;i<8;++i) { const char c=char(load(at+i,1)); if (!c) break; resource+=c; }
        if (resource!=name) continue;
        const auto address=uint32_t(load(at+8,4)), length=uint32_t(load(at+12,4));
        if (!length || !output_buffer(address,length) || !output_buffer(data,4) || !output_buffer(size,4) ||
            data%4 || size%4 || data==size) throw std::runtime_error("invalid XEX resource outputs or range");
        store(data,address,4); store(size,length,4); ctx.r3.u64=0; return;
    }
}
void initialize_imports() {
#ifdef CORE_IMPORT_METRICS
    imports_begin=std::chrono::steady_clock::now();
#endif
    const struct { const char* name; ImportFunction host; } bindings[] = {
        {"__imp__RtlInitAnsiString",init_ansi_string},
        {"__imp__NtCreateFile",file_open},
        {"__imp__NtReadFile",file_read},
        {"__imp__NtQueryInformationFile",file_query},
        {"__imp__NtQueryFullAttributesFile",file_query_full_attributes},
        {"__imp__NtSetInformationFile",file_set_information},
        {"__imp__NtClose",file_close},
        {"__imp__EtxProducerRegister",etx_unavailable},
        {"__imp__ExGetXConfigSetting",xconfig},
        {"__imp__XGetGameRegion",game_region},
        {"__imp__XamNuiGetDeviceStatus",nui_status},
        {"__imp__XamGetSystemVersion",system_version},
        {"__imp__NetDll_WSAStartup",winsock_startup},
        {"__imp__XamNotifyCreateListener",notification_create},
        {"__imp__XNotifyPositionUI",notification_position},
        {"__imp__XNotifyGetNext",notification_next},
        {"__imp__XamShowNuiSigninUI",system_ui},
        {"__imp__XamShowNuiGuideUI",system_ui},
        {"__imp__XamShowNuiFriendsUI",system_ui},
        {"__imp__XamShowNuiPartyUI",system_ui},
        {"__imp__XamShowNuiGamerCardUIForXUID",system_ui},
        {"__imp__XamShowNuiTroubleshooterUI",kinect_troubleshooter_ui},
        {"__imp__XamShowNuiControllerRequiredUI",system_ui_closed},
        {"__imp__XamShowNuiMessageBoxUI",nui_message_box},
        {"__imp__XamShowMessageBoxUIEx",message_box_extended},
        {"__imp__XamShowNuiDeviceSelectorUI",device_selector},
        {"__imp__XamIsUIActive",system_ui_active},
        {"__imp__XamUserGetXUID",user_xuid},
        {"__imp__XamUserCheckPrivilege",user_privilege},
        {"__imp__XamUserReadProfileSettings",user_profile_settings},
        {"__imp__XamContentCreateEx",content_create},
        {"__imp__XamContentGetCreator",content_creator},
        {"__imp__XamContentClose",content_close},
        {"__imp__XamContentGetDeviceState",content_device_state},
        {"__imp__XamUserGetSigninState",user_signin},
        {"__imp__XamUserGetName",user_name},
        {"__imp__XamInputGetState",input_state},
        {"__imp__XamInputSetState",input_vibration},
        {"__imp__HidReadKeys",hid_keys},
        {"__imp__XamInputGetKeystrokeEx",keystroke},
        {"__imp__XamContentOpenFile",content_open},
        {"__imp__KeEnterCriticalRegion",critical_region},
        {"__imp__KeLeaveCriticalRegion",critical_region},
        {"__imp__ExRegisterTitleTerminateNotification",title_terminate_notification},
        {"__imp__KeWaitForSingleObject",kernel_wait},
        {"__imp__KeSetEvent",kernel_event_set},
        {"__imp__KeResetEvent",kernel_event_reset},
        {"__imp__KeWaitForMultipleObjects",kernel_wait_multiple},
        {"__imp__XAudioGetSpeakerConfig",audio_speaker},
        {"__imp__XAudioGetVoiceCategoryVolume",audio_volume},
        {"__imp__KeDelayExecutionThread",delay_execution},
        {"__imp___snprintf",format_printf<true,false>},
        {"__imp___vsnprintf",format_printf<true,true>},
        {"__imp__sprintf",format_printf<false,false>},
        {"__imp__vsprintf",format_printf<false,true>},
        {"__imp__XAudioRegisterRenderDriverClient",audio_register},
        {"__imp__XAudioUnregisterRenderDriverClient",audio_unregister},
        {"__imp__XAudioSubmitRenderDriverFrame",audio_submit},
        {"__imp__RtlMultiByteToUnicodeN",multibyte_unicode},
        {"__imp__XMsgStartIORequest",message_start},
        {"__imp__XMsgInProcessCall",message_in_process},
        {"__imp__XMsgStartIORequestEx",message_start_extended},
        {"__imp__XamAvatarInitialize",avatar_initialize},
        {"__imp__XamAvatarShutdown",avatar_shutdown},
        {"__imp__XamAvatarManifestGetBodyType",avatar_body},
        {"__imp__XamAvatarGetAssets",avatar_assets},
        {"__imp__XamAvatarGetAssetsResultSize",avatar_assets_size},
        {"__imp__XamAvatarGetManifestLocalUser",avatar_manifest},
        {"__imp__NtSetEvent",event_set},
        {"__imp__NtCreateEvent",event_create},
        {"__imp__NtClearEvent",event_clear},
        {"__imp__NtCreateSemaphore",semaphore_create},
        {"__imp__NtReleaseSemaphore",semaphore_release},
        {"__imp__NtWaitForSingleObjectEx",wait_single},
        {"__imp__NtWaitForMultipleObjectsEx",wait_multiple},
        {"__imp__MmQueryAddressProtect",query_protection},
        {"__imp__ExCreateThread",create_guest_thread},
        {"__imp__NtResumeThread",resume_guest_thread},
        {"__imp__NtSuspendThread",suspend_guest_thread},
        {"__imp__ObReferenceObjectByHandle",reference_thread},
        {"__imp__ExTerminateThread",terminate_guest_thread},
        {"__imp__KeSetBasePriorityThread",set_thread_priority},
        {"__imp__KeQueryBasePriorityThread",query_thread_priority},
        {"__imp__KeSetAffinityThread",set_thread_affinity},
        {"__imp__ObDereferenceObject",dereference_thread},
        {"__imp__XexGetModuleHandle",module_handle},
        {"__imp__XexGetModuleSection",module_section},
        {"__imp__MmQueryStatistics",query_statistics},
        {"__imp__XGetVideoMode",video_mode},
        {"__imp__XexLoadImage",load_image},
        {"__imp__XexGetProcedureAddress",get_procedure},
        {"__imp__XexUnloadImage",unload_image},
        {"__imp__RtlNtStatusToDosError",status_to_dos},
        {"__imp__KeGetCurrentProcessType",process_type},
        {"__imp__RtlImageXexHeaderField",header_field},
        {"__imp__RtlInitializeCriticalSection",initialize_section},
        {"__imp__RtlInitializeCriticalSectionAndSpinCount",initialize_section_spin},
        {"__imp__RtlEnterCriticalSection",enter_section},
        {"__imp__RtlLeaveCriticalSection",leave_section},
        {"__imp__HalReturnToFirmware",terminate},
        {"__imp__XamLoaderTerminateTitle",terminate},
        {"__imp__NtAllocateVirtualMemory",allocate_virtual},
        {"__imp__NtFreeVirtualMemory",free_virtual},
        {"__imp__KeQueryPerformanceFrequency",performance_frequency},
        {"__imp__KeQuerySystemTime",query_time},
        {"__imp__KeTlsAlloc",tls_allocate},
        {"__imp__KeTlsSetValue",tls_set},
        {"__imp__KeTlsGetValue",tls_get},
        {"__imp__XexCheckExecutablePrivilege",check_privilege},
        {"__imp__MmAllocatePhysicalMemoryEx",allocate_physical},
        {"__imp__MmFreePhysicalMemory",free_physical},
        {"__imp__MmQueryAllocationSize",query_allocation_size},
        {"__imp__XMACreateContext",xma_create},
        {"__imp__XMAReleaseContext",xma_release},
        {"__imp__MmGetPhysicalAddress",mm_physical_address},
        {"__imp__MmMapIoSpace",mm_map_io},
    };
    for (auto& entry:imports) for (const auto& binding:bindings)
        if (!std::strcmp(entry.name,binding.name)) entry.host=binding.host;
    if (local_profile().enabled) {
        const struct { const char* name; ImportFunction host; } storage_bindings[]={
            {"__imp__NtOpenFile",file_open_existing},
            {"__imp__NtWriteFile",file_write},
            {"__imp__NtFlushBuffersFile",file_flush},
            {"__imp__NtDeleteFile",file_delete},
            {"__imp__XamContentGetDeviceData",content_device_data},
            {"__imp__XamContentCreateEnumerator",content_enumerator},
            {"__imp__XamContentCreateDeviceEnumerator",content_device_enumerator},
            {"__imp__XamEnumerate",content_enumerate},
            {"__imp__XamUserCreateAchievementEnumerator",achievement_enumerator},
        };
        for (auto& entry:imports) for (const auto& binding:storage_bindings)
            if (!std::strcmp(entry.name,binding.name)) entry.host=binding.host;
    }
    for (auto& entry:imports) {
        entry.session=logic_session_import(entry.name);
        auto& table=std::string_view(entry.module)=="xam.xex" ? xam_ordinals : kernel_ordinals;
        if (entry.ordinal>=table.size() || table[entry.ordinal]) throw std::runtime_error("invalid import table");
        table[entry.ordinal]=&entry;
    }
}
void import(PPCContext& ctx, const char* module, uint32_t ordinal) {
    const auto& table=std::string_view(module)=="xam.xex" ? xam_ordinals : kernel_ordinals;
    if (ordinal<table.size() && table[ordinal] && std::string_view(module)==table[ordinal]->module) {
        auto& entry=*table[ordinal];
        if(entry.session)logic_rate_session_attempt();
#ifdef CORE_IMPORT_METRICS
        entry.calls.fetch_add(1,std::memory_order_relaxed);
#endif
        guest_thread->pc=uint32_t(ctx.lr)-4;
        guest_thread->last_import = entry.name;
        if (!entry.logged.load(std::memory_order_relaxed) && !entry.logged.exchange(true,std::memory_order_relaxed))
            core::diagnostic_log("BOOT import=%s module=%s ordinal=%u pc=0x%08X implemented=%s\n",
                         entry.name,module,ordinal,guest_thread->pc,entry.host ? "yes" : "no");
        if (entry.host) entry.host(ctx);
        else {
            core::diagnostic_log("BOOT missing-arguments r3=0x%08X r4=0x%08X r5=0x%08X r6=0x%08X r7=0x%08X r8=0x%08X r9=0x%08X r10=0x%08X\n",
                ctx.r3.u32,ctx.r4.u32,ctx.r5.u32,ctx.r6.u32,ctx.r7.u32,ctx.r8.u32,ctx.r9.u32,ctx.r10.u32);
            throw std::runtime_error(std::string("unimplemented import: ")+entry.name);
        }
        return;
    }
    throw std::runtime_error("import ordinal absent from pinned image");
}
}
