// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "live/device.h"
#include "live/state.h"
#include "shaders/container.h"

namespace live_fixture {
using namespace core::live;
using namespace sfr::shaders;
namespace c=core::capture;
inline std::vector<uint8_t> fixture(bool vertex) {
    std::vector<uint8_t> bytes(512+(vertex?36:24));
    auto put=[&](size_t at,uint32_t v){store_be32(bytes,at,v);};
    put(0,0x102a1100|uint32_t(vertex));put(4,512);put(8,uint32_t(bytes.size()-512));put(16,128);put(24,36);
    put(40,uint32_t(bytes.size()-512));put(64,1);
    put(128,160);put(132,28);put(136,28);put(144,vertex?0:1);put(148,32);
    if(!vertex){put(164,80);put(168,2u<<16);put(172,1u<<16);put(176,120);bytes[212]='s';}
    put(512,vertex?0x12001:0x1001);put(516,0x2000);
    if(vertex){put(524,(31u<<20)|(2u<<25));put(528,(57u<<16)|0xA88);put(532,3);put(536,0xF803E);put(544,0xE0000000);}
    else {put(524,0xF8000);put(532,0);}
    return bytes;
}
struct Stream {
    std::vector<c::Command> commands;
    std::vector<std::byte> bytes;
    void push(c::Op op,uint32_t address,uint64_t value,std::span<const std::byte> payload) {
        commands.push_back({op,uint32_t(bytes.size()),uint32_t(payload.size()),address,value});bytes.insert(bytes.end(),payload.begin(),payload.end());
    }
    template<class T> void push(c::Op op,const T& value) {push(op,0,0,std::as_bytes(std::span(&value,1)));}
    void shader(uint32_t object,bool vertex) {
        auto raw=fixture(vertex);c::payload::Event e{};e.site.pc=vertex?0x824ED770:0x824ED588;e.result=object;e.shader_size=uint32_t(raw.size());
        std::vector<std::byte> b(sizeof(e)+raw.size());std::memcpy(b.data(),&e,sizeof(e));std::memcpy(b.data()+sizeof(e),raw.data(),raw.size());push(c::Op::observer,0,0,b);
    }
    void send(Device& device) {device.record({commands,bytes});commands.clear();bytes.clear();}
};
}
