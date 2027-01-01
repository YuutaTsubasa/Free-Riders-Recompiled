// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace core::capture {
enum class Op:uint32_t {
    device=0,bytes=1,lifetime=2,mapping=3,inputs=4,draw=5,clear=6,resolve=7,
    end_frame=8,callback=9,lock=10,observer=11,raw=12,unlock=13,ring_finish=14,readback=15,check=16
};
// Native little-endian arena envelope. Payload offsets are relative to its owning Stream.
// core-live L0: type/flags/aux share bytes 0..3; a=offset, b=length, c=address, e=value.
// L0 Op numbers differ (clear=0/end_frame=1/resize=2/shutdown=3); translate them by name.
struct Command { Op type;uint32_t offset,length,address;uint64_t value; };
static_assert(std::is_standard_layout_v<Command> && std::is_trivially_copyable_v<Command>);
static_assert(sizeof(Op)==4 && sizeof(Command)==24 && alignof(Command)==8);
static_assert(offsetof(Command,type)==0 && offsetof(Command,offset)==4 &&
              offsetof(Command,length)==8 && offsetof(Command,address)==12 && offsetof(Command,value)==16);
// Owned payloads shared by the recorder and its live/diagnostic consumers.
namespace payload {
struct Site {uint32_t pc,lr;};
struct Plan {uint32_t device,indexed,start,count,up,drawing,targets;};
struct Draw {Site site;uint32_t device,primitive,start,count;int32_t base;uint32_t indexed,up,stride,up_draw;};
struct Clear {Site site;uint32_t device,count,rectangles,flags,color,stencil;uint64_t depth;};
struct Resolve {Site site;uint32_t device;std::array<uint32_t,8> args;uint64_t depth;uint32_t s92,s100;};
struct Event {Site site;std::array<uint64_t,8> args;uint32_t result,resource,depth,shader_size;};
struct Raw {uint32_t pc,address,base,unit;uint64_t mask;};
struct Lock {Site site;uint32_t header,address,length;};
// Op::check value: 0 CPU hash, 1 poll pages, 2 withheld range, 3 invalidation only, 4 CPU+GPU hash (fixture).
struct Check {uint32_t address,length,kind,slot,pc,lr;uint64_t hash;};
}

}
