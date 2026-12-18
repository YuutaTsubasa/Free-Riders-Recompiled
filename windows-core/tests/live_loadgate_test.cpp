// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/load_gate.h"
#include <iostream>
#include <map>

using namespace core::live;
#define CHECK(x) do {if(!(x))throw std::runtime_error(#x);}while(false)
struct Memory {
    std::map<uint64_t,uint8_t> bytes;
    void put(uint64_t at,uint32_t value,unsigned width=4) {
        for(unsigned i=0;i<width;++i)bytes[at+i]=uint8_t(value>>(8*(width-1-i)));
    }
    std::optional<uint32_t> read(uint64_t at,unsigned width) const {
        if(!at || at+width>(1ull<<32) || (width==4 && (at&3)))return {};
        uint32_t value=0;
        for(unsigned i=0;i<width;++i){const auto it=bytes.find(at+i);if(it==bytes.end())return {};value=(value<<8)|it->second;}
        return value;
    }
    LoadGateGuest guest(uint32_t caller=0x20000,bool final_check=true) const {
        return loadgate_guest([&](uint64_t at,unsigned width){return read(at,width);},caller,final_check);
    }
    Memory() {
        put(0x83E52F8C,0x10000);put(0x10050,0x20000);put(0x10080,4);put(0x1009C,0);put(0x100A0,1);
        put(0x20000,0x8219EB78);put(0x2000C,4);put(0x2008C,0);put(0x82B0569F,1,1);
        put(0x20008,1);put(0x20862,10,1);put(0x83E53154,0x30000);put(0x3006C,0,1);
        put(0x30000,0x82198C18);
        put(0x83E52FDC,0x40000);put(0x40048,0);
    }
};
int main() try {
    CHECK(loadhook_enabled("on") && !loadhook_enabled("off"));
    for(auto bad:{"","none","ON","true"}) {
        bool rejected=false;try{loadhook_enabled(bad);}catch(const std::runtime_error&){rejected=true;}CHECK(rejected);
    }
    Memory memory;const auto valid=memory.guest();
    CHECK(valid.supported && valid.final_loading && !valid.unexpected && valid.course==4);
    CHECK(memory.guest(0,false).supported && !memory.guest(0,false).final_loading);
    CHECK(memory.guest(0x20004).unexpected);
    for(auto [at,width]:{std::pair<uint64_t,unsigned>{0x83E52F8C,4},{0x10050,4},{0x10080,4},{0x1009C,4},
        {0x100A0,4},{0x20000,4},{0x2000C,4},{0x2008C,4},{0x82B0569F,1},{0x20008,4},{0x20862,1},
        {0x83E53154,4},{0x30000,4},{0x3006C,1},{0x83E52FDC,4},{0x40048,4}}) {
        auto broken=memory;broken.bytes.erase(at+width-1);CHECK(broken.guest().unexpected);
    }
    for(uint32_t bad:{0u,1u,0xFFFFFFFCu})for(uint64_t at:{0x83E52F8Cull,0x10050ull,0x83E53154ull,0x83E52FDCull}) {
        auto broken=memory;broken.put(at,bad);CHECK(broken.guest().unexpected);
    }
    for(uint32_t state:{0u,2u,10u,11u}) {auto other=memory;other.put(0x20008,state);CHECK(other.guest().supported && !other.guest().final_loading);}
    for(uint32_t state=0;state<10;++state){auto other=memory;other.put(0x20862,state,1);CHECK(!other.guest().final_loading);}
    {auto other=memory;other.put(0x20862,11,1);CHECK(other.guest().unexpected);}
    {auto other=memory;other.put(0x3006C,1,1);CHECK(!other.guest().final_loading);}
    {auto other=memory;other.put(0x40048,1);CHECK(!other.guest().final_loading);}
    CHECK(valid.legacy && valid.kind==0 && valid.variant==1 && valid.table==0x8219EB78 && valid.mode==4);
    {auto other=memory;other.put(0x20000,0x8219ECF0);other.put(0x2000C,1);CHECK(other.guest().supported && other.guest().legacy);}
    {auto other=memory;other.put(0x2000C,6);other.put(0x1009C,1);CHECK(other.guest().supported && other.guest().legacy);}
    for(auto [at,value,width]:{std::array<uint64_t,3>{0x20000,0x8219EAD0,4},
        {0x2008C,1,4},{0x82B0569F,2,1},{0x82B0569F,0,1},{0x1009C,2,4},{0x1009C,5,4}}) {
        auto other=memory;other.put(at,uint32_t(value),unsigned(width));CHECK(!other.guest().supported && !other.guest().legacy);
    }
    // B1 solo rule: every mode of each solo race kind, as the race constructor sub_82246818 dispatches it. Each case
    // also runs the final loading contract (main state 1, substate 10, loading screen shown, manager drained).
    struct Mode {uint32_t kind,variant,table,mode;bool legacy;};
    const Mode modes[]={
        {0,1,0x8219EB78,1,false}, // the user's Time Attack run: RACE_UNSUPPORTED vtable=8219EB78 mode=1 cfg6=0
        {0,2,0x8219EB78,1,false},{0,1,0x8219EB78,2,false},{0,2,0x8219EB78,3,false},
        {0,1,0x8219EB78,4,true},{0,2,0x8219EB78,4,true}, // menu button 80 (the scripted solo route)
        {0,0,0x8219ECF0,1,true},{0,0,0x8219ECF0,2,false},{0,0,0x8219ECF0,4,false},
        {1,1,0x8219EB78,6,true},{1,1,0x8219EB78,1,false},{1,2,0x8219EB78,4,false}, // story/missions
        {3,1,0x8219FAA0,1,false},{4,1,0x8219EBE8,1,false},{4,2,0x8219EBE8,4,false}};
    for(const auto& m:modes) {
        auto other=memory;other.put(0x1009C,m.kind);other.put(0x100A0,m.variant);other.put(0x20000,m.table);other.put(0x2000C,m.mode);
        const auto guest=other.guest();
        CHECK(guest.supported && guest.final_loading && !guest.unexpected && guest.legacy==m.legacy);
        CHECK(guest.kind==m.kind && guest.variant==m.variant && guest.table==m.table && guest.mode==m.mode);
        CHECK(other.guest(0,false).supported && !other.guest(0,false).final_loading);
        PsoLoadGate on;on.constructed(guest);CHECK(on.capable);
        PsoLoadGate off;off.solo=false;off.constructed(guest);CHECK(off.capable==m.legacy);
        const auto phase=loadgate_phase(guest);
        CHECK(m.variant==0?!phase:phase && *phase==(m.variant==2?2u:3u)+2*3); // course 4: 4d=8, 4n=9
        auto loading=other;loading.put(0x20862,9,1);CHECK(loading.guest().supported && !loading.guest().final_loading);
    }
    // A controller that is not the one the constructor installs for the kind stays unsupported in every mode.
    for(const auto& m:std::initializer_list<Mode>{{0,1,0x8219ECF0,2,false},{0,0,0x8219EB78,1,false},{1,1,0x8219ECF0,1,false},
        {2,1,0x8219EC60,1,false},{3,1,0x8219EB78,1,false},{4,1,0x8219FAA0,1,false},{0,1,0x8219EBE8,4,false}}) {
        auto other=memory;other.put(0x1009C,m.kind);other.put(0x100A0,m.variant);other.put(0x20000,m.table);other.put(0x2000C,m.mode);
        CHECK(!other.guest().supported && !other.guest().unexpected);
    }
    CHECK(loadgate_solo_enabled("on") && !loadgate_solo_enabled("off"));
    for(auto bad:{"","solo","legacy","1"}) {
        bool rejected=false;try{loadgate_solo_enabled(bad);}catch(const std::runtime_error&){rejected=true;}CHECK(rejected);
    }
    for(uint32_t course:{0u,9u}){auto other=memory;other.put(0x10080,course);CHECK(other.guest().unexpected);}
    PsoLoadGate gate;gate.constructed(valid);gate.phase(7);
    CHECK(gate.defers_fallback()); // First graphics op precedes final loading: never take the synchronous fallback.
    auto loading=valid;loading.final_loading=false;
    CHECK(gate.poll(loading,9,0,1)==LoadGateResult::pass && !gate.started);
    CHECK(gate.poll(valid,9,100,1)==LoadGateResult::hold && gate.frames_held==1);
    CHECK(gate.poll(valid,9,101,1)==LoadGateResult::hold && gate.frames_held==1);
    gate.snapshot={gate.generation,6,{},true,true}; // Stale epoch cannot claim ready.
    CHECK(gate.poll(valid,9,102,2)==LoadGateResult::hold && gate.frames_held==2);
    gate.snapshot={gate.generation-1,7,{},true,true};
    CHECK(gate.poll(valid,9,103,3)==LoadGateResult::hold);
    gate.snapshot={gate.generation,7,{3,1,0},true,true};
    CHECK(gate.poll(valid,9,120099,4)==LoadGateResult::hold);
    CHECK(gate.poll(valid,9,120100,5)==LoadGateResult::timeout && gate.released && gate.defers_fallback());
    CHECK(gate.poll(valid,9,120101,6)==LoadGateResult::pass); // No second wait, even with a pending snapshot.
    gate.phase(8);CHECK(!gate.released && !gate.snapshot.published && gate.frames_held==0);
    gate.snapshot={gate.generation,8,{3,0,0},true,true};
    CHECK(gate.poll(valid,9,200000,7)==LoadGateResult::ready && !gate.frames_held);
    CHECK(gate.poll(valid,9,200001,8)==LoadGateResult::pass); // Original's NUI handshake can still return false.
    const auto generation=gate.generation;gate.constructed(valid);CHECK(gate.generation==generation+1 && !gate.released);
    gate.snapshot={generation,8,{},true,true};CHECK(gate.poll(valid,9,0,1)==LoadGateResult::hold); // Reused race address.
    gate.snapshot={gate.generation,8,{3,1,1},true,true};CHECK(gate.poll(valid,9,1,2)==LoadGateResult::failed && gate.defers_fallback());
    gate.constructed(valid);gate.snapshot={gate.generation,8,{},true,false};
    CHECK(gate.poll(valid,9,0,1)==LoadGateResult::bypass && gate.released); // Manifest/diagnostic rollback.
    for(uint32_t phase:{0u,1u,2u,18u}) {
        gate.solo=false;gate.constructed(valid);CHECK(gate.poll(valid,phase,0,1)==LoadGateResult::bypass && !gate.defers_fallback());
        // B1: the final poll arrives without this race's course phase (`phase=boot` in the user's log): ask once for
        // the phase the race implies, hold on the new epoch, and fail open if the phase still does not match.
        gate.solo=true;gate.constructed(valid);
        CHECK(gate.poll(valid,phase,0,1)==LoadGateResult::rephase && gate.requested_phase==9 && gate.defers_fallback());
        CHECK(gate.poll(valid,phase,1,2)==LoadGateResult::bypass && !gate.defers_fallback()); // backend could not switch
        gate.constructed(valid);CHECK(gate.poll(valid,phase,0,1)==LoadGateResult::rephase);
        gate.phase(30);CHECK(gate.poll(valid,9,1,2)==LoadGateResult::hold && gate.started && gate.owner.course==4);
        gate.snapshot={gate.generation,30,{4,0,0},true,true};CHECK(gate.poll(valid,9,2,3)==LoadGateResult::ready);
    }
    {   // A variant without a proven course phase ('t') or an unknown variant keeps the fail-open bypass.
        for(uint32_t variant:{0u,3u,0x100u}) {
            auto t=valid;t.variant=variant;gate.constructed(t);CHECK(gate.poll(t,0,0,1)==LoadGateResult::bypass);
        }
    }
    gate.constructed(valid);CHECK(gate.poll(valid,21,0,1)==LoadGateResult::hold); // Sound-first course 4 d/n union.
    gate.phase(9);CHECK(gate.poll(valid,9,1,2)==LoadGateResult::hold); // Refinement rearms the epoch.
    auto invalid=valid;invalid.unexpected=true;
    CHECK(gate.poll(invalid,9,2,3)==LoadGateResult::bypass && !gate.defers_fallback());
    auto other=valid;other.controller+=4;gate.constructed(valid);
    CHECK(gate.poll(other,9,0,1)==LoadGateResult::bypass);
    gate.constructed({});CHECK(!gate.defers_fallback() && gate.poll(valid,9,0,1)==LoadGateResult::pass);
    gate.constructed(valid);gate.phase(10);gate.snapshot={gate.generation,10,{},true,true};
    CHECK(gate.poll(valid,9,0,1)==LoadGateResult::ready);
    auto next=valid;next.course=5;next.final_loading=false;
    CHECK(gate.poll(next,9,1,2)==LoadGateResult::pass && gate.capable);
    gate.phase(11);next.final_loading=true;gate.snapshot={gate.generation,11,{},true,true};
    CHECK(gate.poll(next,10,2,3)==LoadGateResult::ready); // Consecutive GP course, same controller.
    {auto legacy=gate;legacy.solo=false;auto sixth=next;sixth.course=6;
        CHECK(legacy.poll(sixth,10,3,4)==LoadGateResult::bypass && !legacy.released);}
    // B1: a next course on the same controller whose archive did not open yet: rephase instead of bypass.
    next.course=6;CHECK(gate.poll(next,10,3,4)==LoadGateResult::rephase && gate.requested_phase==13);
    gate.phase(12);CHECK(!gate.released && gate.poll(next,13,4,5)==LoadGateResult::hold);
    gate.snapshot={gate.generation,12,{},true,true};CHECK(gate.poll(next,13,5,6)==LoadGateResult::ready);
    std::cout<<"live loadgate checks passed\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
