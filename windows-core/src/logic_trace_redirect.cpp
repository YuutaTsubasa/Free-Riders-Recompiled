// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic_trace_redirect.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace core::logic_trace {
void install_redirects(std::span<const Redirect> entries) {
#if !defined(_M_X64)
    throw std::runtime_error("CORE_LOGIC_TRACE requires Windows x64");
#else
    constexpr size_t size=14;
    struct Patch { void* address; std::array<unsigned char,size> before,after; DWORD protection=0; uint32_t guest=0; };
    std::vector<Patch> patches;
    std::vector<uint32_t> guests;
    for (const auto& e:entries) {
        if (std::find(guests.begin(),guests.end(),e.guest)!=guests.end())
            throw std::runtime_error("CORE_LOGIC_TRACE: duplicate guest entry");
        guests.push_back(e.guest);
        DWORD64 image=0;
        const auto address=reinterpret_cast<DWORD64>(e.original);
        const auto function=RtlLookupFunctionEntry(address,&image,nullptr);
        MEMORY_BASIC_INFORMATION memory{};
        if (!e.original || !e.traced || e.original==e.traced || !function || image+function->BeginAddress!=address ||
            function->EndAddress-function->BeginAddress<size ||
            !VirtualQuery(e.original,&memory,sizeof(memory)) || memory.State!=MEM_COMMIT ||
            !(memory.Protect&(PAGE_EXECUTE|PAGE_EXECUTE_READ|PAGE_EXECUTE_READWRITE|PAGE_EXECUTE_WRITECOPY)) ||
            address+size>reinterpret_cast<DWORD64>(memory.BaseAddress)+memory.RegionSize)
            throw std::runtime_error("CORE_LOGIC_TRACE: unrecognized native function range at guest "+std::to_string(e.guest));
        bool alias=false;
        for (const auto& p:patches) {
            const auto previous=reinterpret_cast<DWORD64>(p.address);
            if (address==previous) {
                std::fprintf(stderr,"LOGIC_TRACE native_alias guest=0x%08X canonical=0x%08X caller=preserved\n",e.guest,p.guest);
                alias=true;break;
            }
            if (address<previous+size && previous<address+size)
                throw std::runtime_error("CORE_LOGIC_TRACE: overlapping native functions");
        }
        if (alias) continue;
        Patch p{}; p.address=e.original; p.guest=e.guest;
        std::memcpy(p.before.data(),e.original,size);
        if (p.before[0]==0xFF && p.before[1]==0x25)
            throw std::runtime_error("CORE_LOGIC_TRACE: native entry already redirected");
        p.after[0]=0xFF; p.after[1]=0x25;
        std::memcpy(p.after.data()+6,&e.traced,sizeof(e.traced));
        patches.push_back(p);
    }
    size_t writable=0;
    for (;writable<patches.size();++writable) {
        auto& p=patches[writable];
        if (!VirtualProtect(p.address,size,PAGE_EXECUTE_READWRITE,&p.protection)) break;
    }
    if (writable!=patches.size()) {
        while (writable) { auto& p=patches[--writable]; DWORD ignored; VirtualProtect(p.address,size,p.protection,&ignored); }
        throw std::runtime_error("CORE_LOGIC_TRACE: cannot make native entries writable");
    }
    for (const auto& p:patches) std::memcpy(p.address,p.after.data(),size);
    bool ok=FlushInstructionCache(GetCurrentProcess(),nullptr,0)!=0;
    // Restore in reverse order: multiple functions may share the same protection page.
    for (auto i=patches.rbegin();i!=patches.rend();++i) {
        DWORD ignored; if (!VirtualProtect(i->address,size,i->protection,&ignored)) ok=false;
    }
    if (!ok) {
        for (auto& p:patches) {
            DWORD ignored;
            if (VirtualProtect(p.address,size,PAGE_EXECUTE_READWRITE,&ignored)) std::memcpy(p.address,p.before.data(),size);
        }
        FlushInstructionCache(GetCurrentProcess(),nullptr,0);
        for (auto i=patches.rbegin();i!=patches.rend();++i) { DWORD ignored; VirtualProtect(i->address,size,i->protection,&ignored); }
        throw std::runtime_error("CORE_LOGIC_TRACE: native entry installation rolled back");
    }
#endif
}
}
