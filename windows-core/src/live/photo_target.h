// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "photo_probe.h"
#include "race_state.h"
#include <bit>

namespace core::live::photo {
// Read once at a paused recording boundary, before any host camera offset; no draw/palette search.
template<class Read> std::optional<std::array<double,3>> rider_target(Read read) {
    const auto pointer=[&](uint64_t at) {const auto p=read(at,4);return p && *p && !(*p&3)?uint64_t(*p):0;};
    if(!race_running(read,true))return {};
    const auto views=pointer(0x83E52F5C),manager=pointer(0x83E52FDC),services=pointer(0x83E516A0);
    if(!views || read(views+152,4)!=1 || read(views+156,4)!=1 || !manager || !services)return {};
    const auto locals=read(0x82B0569F,1),count=read(manager+20,4),end=read(manager+40,4);
    const auto begin=pointer(manager+36);
    if(!locals || *locals<1 || *locals>2 || !count || !end || !begin || *end<=begin ||
       (*end-begin)%4 || (*end-begin)/4>*count)return {};
    const auto rider=pointer(begin),table=pointer(services+116);
    const auto cameras=table?pointer(table+8):0;
    const auto cameras_end=table?read(table+12,4):std::nullopt;
    if(!rider || !cameras || !cameras_end || *cameras_end<cameras+4)return {};
    const auto camera=pointer(cameras);
    if(!camera)return {};
    // 8222B6F8 selects camera[local view]; 822AAE30 passes its +32 view and +416 projection to the rider draw.
    interp::M4 view{};
    for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j) {
        const auto bits=read(camera+32+i*16+j*4,4);if(!bits)return {};
        view[j][i]=std::bit_cast<float>(*bits); // Guest row vectors -> host column vectors.
    }
    if(!finite(view) || std::abs(view[3][3]-1)>1e-4)return {};
    for(unsigned i=0;i<3;++i) {
        if(std::abs(view[3][i])>1e-4)return {};
        for(unsigned j=0;j<3;++j) {
            double dot=0;for(unsigned k=0;k<3;++k)dot+=view[i][k]*view[j][k];
            if(std::abs(dot-(i==j?1:0))>1e-3)return {};
        }
    }
    std::array<double,3> world{},target{};
    // PLAYER_MOTION / race_boarding: first initialized local rider, world position at +288 (not HUD record +808).
    for(unsigned i=0;i<3;++i) {
        const auto bits=read(rider+288+i*4,4);if(!bits)return {};
        world[i]=std::bit_cast<float>(*bits);if(!std::isfinite(world[i]))return {};
    }
    for(unsigned i=0;i<3;++i) {
        target[i]=view[i][3];for(unsigned j=0;j<3;++j)target[i]+=view[i][j]*world[j];
        if(!std::isfinite(target[i]))return {};
    }
    return target;
}
}
