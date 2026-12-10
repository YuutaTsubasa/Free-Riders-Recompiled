// SPDX-License-Identifier: GPL-3.0-or-later
// Bounds checks adapted from prepare_shaders.py in the old GPL-3.0 tree.
#include "container.h"
#include "asset_index.h"
#include <algorithm>
#include <fstream>
#include <set>
#include <stdexcept>
#include <xxhash.h>

namespace sfr::shaders {
namespace {
void need(bool value, const char* reason) { if (!value) throw std::invalid_argument(reason); }
void range(size_t at, size_t count, size_t size) { need(at <= size && count <= size - at, "shader range outside container"); }
}
uint32_t be32(std::span<const uint8_t> bytes, size_t at) {
    range(at, 4, bytes.size());
    return uint32_t(bytes[at]) << 24 | uint32_t(bytes[at+1]) << 16 | uint32_t(bytes[at+2]) << 8 | bytes[at+3];
}
void store_be32(std::vector<uint8_t>& bytes, size_t at, uint32_t value) {
    range(at, 4, bytes.size());
    for (unsigned i = 0; i < 4; ++i) bytes[at+i] = uint8_t(value >> (24 - 8*i));
}
Container validate_container(std::span<const uint8_t> bytes) {
    need(bytes.size() >= 36 && bytes.size() <= 1024*1024, "invalid shader container size");
    const auto word = [&](size_t at) { return be32(bytes, at); };
    need((word(0)&~0x21u) == 0x102a1100, "invalid shader container magic/stage");
    Container c{(word(0)&1) ? ShaderType::vertex : ShaderType::pixel, word(4), word(8), word(24), word(16), word(20)};
    need(c.virtual_size >= 36 && c.physical_size > 0 && c.virtual_size + c.physical_size == bytes.size(), "invalid shader container extent");
    if(word(0)&32) {
        // Driver-resolved vertex variants carry two additional relative tables.
        for(size_t at:{size_t(28),size_t(32)})range(word(at),4,c.virtual_size);
    } else need(word(28) == 0 && word(32) == 0, "invalid shader reserved fields");
    auto vr = [&](size_t at, size_t n) { range(at,n,c.virtual_size); need(at % 4 == 0, "unaligned shader structure"); };
    auto zstr = [&](size_t at) {
        range(at,1,c.virtual_size);
        size_t end = at;
        while (end < c.virtual_size && bytes[end]) {
            need(bytes[end] >= 32 && bytes[end] < 127, "non-ASCII shader name"); ++end;
        }
        need(end < c.virtual_size, "unterminated shader name");
    };
    vr(c.shader,24);
    const size_t physical = word(c.shader), code_size = word(c.shader+4);
    need(code_size && code_size % 12 == 0, "invalid instruction block size");
    range(physical, code_size, c.physical_size);
    const uint32_t ni = (word(c.shader+20)>>5)&31;
    if (c.type == ShaderType::vertex) {
        vr(c.shader,36);
        const uint32_t skip = word(c.shader+24), count = word(c.shader+28);
        need(skip <= 64 && count <= 256, "too many vertex elements");
        vr(c.shader+36, size_t(skip+count+ni)*4);
        for (uint32_t i=0; i<count; ++i) need(((word(c.shader+36+4*(skip+i))>>12)&15) <= 13, "invalid vertex semantic");
    } else vr(c.shader,32+4*ni);
    const size_t interp = c.shader + (c.type == ShaderType::vertex ? 36 + 4*(word(c.shader+24)+word(c.shader+28)) : 32);
    for (uint32_t i=0; i<ni; ++i) {
        const uint32_t v = word(interp+4*i), usage = (v>>4)&15, index = v&15;
        need(usage<=13 && index<16, "invalid interpolator semantic");
    }
    need(c.constants != 0,"shader has no constant table");
    vr(c.constants,32);
    vr(c.constants,word(c.constants));
    need(word(c.constants) >= 32 && word(c.constants+4) == 28, "invalid constant table");
    size_t cb = c.constants+4, nc = word(cb+12), ci = cb+word(cb+16);
    need(nc <= 1024,"too many constants"); vr(ci,nc*20);
    zstr(cb+word(cb+4)); if (word(cb+24)) zstr(cb+word(cb+24));
    for (size_t i=0; i<nc; ++i) {
        size_t at=ci+i*20; zstr(cb+word(at));
        const uint32_t meta=word(at+4), set=meta>>16, reg=meta&65535, tail=word(at+8), count=tail>>16;
        need(set <= 3 && (tail&65535) == 0 && count > 0,"invalid constant register metadata");
        uint32_t limit = set == 0 ? 16 : set == 1 ? 32 : set == 2 ? 256 : 16;
        need(reg < limit && count <= limit-reg,"constant register range overflow");
        vr(cb+word(at+12),16);
        if (word(at+16)) range(cb+word(at+16),1,c.virtual_size);
    }
    if (c.definitions) {
        vr(c.definitions,20); size_t declared=c.definitions+word(c.definitions+16),end=c.virtual_size;
        need(declared>=c.definitions+20 && declared<=c.virtual_size,"invalid default table");
        size_t at=c.definitions+20;
        while (true) { range(at,4,end); if (!word(at)) break; range(at,8,end);
            size_t count=word(at)&65535; range(word(at+4),((count+3)/4)*16,c.physical_size); at+=8; }
        at+=4;
        while (true) { range(at,4,end); if (!word(at)) break; size_t count=word(at)&65535;
            range(at,8+count*4,end); at+=8+count*4; }
    }
    for (size_t at=0; at<code_size; at+=4) c.code.push_back(word(c.virtual_size+physical+at));
    size_t end=code_size;
    std::vector<uint64_t> flow;
    for (size_t at=0; at<end; at+=12) {
        need(at+12<=end,"invalid control flow boundary");
        const auto* w=c.code.data()+at/4;
        for (uint64_t v : {uint64_t(w[0])|(uint64_t(w[1]&65535)<<32), uint64_t(w[1]>>16)|(uint64_t(w[2])<<16)}) {
            const uint32_t op=uint32_t(v>>44)&15;
            flow.push_back(v);
            if (op == 1 || op == 2 || op == 3 || op == 4 || op == 5 || op == 6 || op == 13 || op == 14) {
                uint32_t address=uint32_t(v)&4095, count=uint32_t(v>>12)&7;
                // An empty EXEC_END is a legal terminator in embedded shaders.
                need((address+count)*12<=code_size,"invalid exec clause");
                if(address)end=std::min(end,size_t(address)*12);
            }
        }
    }
    bool ended=false;
    for(uint64_t v:flow) {
        const uint32_t op=uint32_t(v>>44)&15;
        ended |= op == 2 || op == 4 || op == 6 || op == 14;
        if(op == 1 || op == 2 || op == 3 || op == 4 || op == 5 || op == 6 || op == 13 || op == 14) {
            uint32_t address=uint32_t(v)&4095,count=uint32_t(v>>12)&7,seq=uint32_t(v>>16)&4095;
            // An empty clause (e.g. the EXEC_END terminator with address 0) fetches nothing, so it cannot overlap.
            need(count==0 || address*12>=end,"exec overlaps control flow");
            for(uint32_t i=0;i<count;++i,seq>>=2)c.instructions.emplace_back(address+i,(seq&1)!=0);
        }
    }
    need(ended,"shader has no end opcode");
    c.control_flow=std::move(flow);
    return c;
}
ShaderKey make_key(std::span<const uint8_t> bytes, TranslationOptions options) {
    need(!(options.bits&~15u),"unknown translation option bits");
    auto c=validate_container(bytes);
    return {XXH64(bytes.data(),bytes.size(),0),c.type,options};
}
std::string key_string(const ShaderKey& key) {
    char value[64]; snprintf(value,sizeof(value),"%016llx-%s-%08x",static_cast<unsigned long long>(key.hash),
        key.type == ShaderType::vertex ? "vs" : "ps",key.options.bits); return value;
}
std::vector<ShaderSource> extract_shaders(const std::filesystem::path& root, TranslationOptions options) {
    return scan_shaders(root,options,nullptr);
}
}
