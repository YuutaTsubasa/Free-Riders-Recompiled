// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime.h"
#include "logic_trace.h"
#include "logic_rate_guest.h"
#include <cassert>
#include <fstream>
#include <sstream>
#include <vector>

namespace core {
void diagnostic_log(const char*,...) {}
uint64_t load(uint32_t a,unsigned width) {
    auto& m=*guest_thread->memory;
    switch (width) {
    case 1:return m.load_scalar<uint8_t>(a);
    case 4:return m.load_scalar<uint32_t>(a);
    case 8:return m.load_scalar<uint64_t>(a);
    default:assert(false);return 0;
    }
}
}
__declspec(noinline) PPC_FUNC(logic_trace_test_original) {
    volatile uint32_t data[16]{}; data[ctx.r3.u32&15]=ctx.r3.u32; ctx.r3.u32=data[ctx.r3.u32&15]+1;
}
__declspec(noinline) PPC_FUNC(logic_trace_test_traced) {
    volatile uint32_t data[16]{}; data[ctx.r3.u32&15]=ctx.r3.u32; ctx.r3.u32=data[ctx.r3.u32&15]+2;
}
int main(int argc,char** argv) {
    assert(argc==2);
    GuestMemory memory;
    memory.commit(0x83E50000,0x10000); memory.commit(0x10000,0x50000);
    GuestThreadState thread; thread.memory=&memory; guest_thread=&thread;
    const auto put=[&](uint32_t a,uint32_t v){memory.store_scalar<uint32_t>(a,v);};
    constexpr uint32_t race=0x10000,controller=0x12000,manager=0x14000,list=0x15000,rider=0x16000,component=rider+96,
        object=0x18000,contact_owner=0x1A000,indirection=0x1B000,collider=0x1C000;
    put(0x83E52F8C,race);put(race+80,controller);put(controller+8,11);
    memory.store_scalar<uint64_t>(controller+88,std::bit_cast<uint64_t>(62117.0));
    put(0x83E52FDC,manager);put(manager+20,1);put(manager+36,list);put(manager+40,list+4);put(list,rider);
    put(0x83E53854,4000);put(0x83E5385C,5000);
    put(rider+288,std::bit_cast<uint32_t>(556.661f));put(rider+292,std::bit_cast<uint32_t>(-68.523f));
    put(rider+296,std::bit_cast<uint32_t>(278.934f));put(rider+2180,10);
    unsigned value=100;
    for (unsigned offset:{1284u,1772u,1820u,1828u,1992u,1996u,2408u}) put(component+offset,value++);
    put(object,0x82123456);put(object+192,indirection);put(indirection,contact_owner);
    put(contact_owner+496,1);put(contact_owner+192,std::bit_cast<uint32_t>(.125f));put(contact_owner+196,collider);
    put(collider+156,0);put(collider+164,rider);put(contact_owner+160,3);
    put(contact_owner+80,std::bit_cast<uint32_t>(555.f));put(collider+64,std::bit_cast<uint32_t>(.375f));
    memory.store_scalar<uint8_t>(object+219,1);
    _putenv_s("CORE_LOGIC_TRACE",("file="+std::string(argv[1])+";speed=50;windows=61.9-62.4").c_str());
    core::logic_trace::initialize();
    PPCContext ctx{}; PPCFunc* volatile call=logic_trace_test_original; call(ctx,memory.base()); assert(ctx.r3.u32==2);
    core::active_logic_rate.store(2);
    {
        core::logic_trace::Frame scan(0x82326518,0x82222220,object);
        core::logic_trace::contact(object,rider,collider,.125);
        core::logic_trace::Frame collector(0x823263D0,0x82326BA4,object);
        core::logic_trace::Frame award(0x82280828,0x82326424,rider);
        put(rider+2180,11);
        core::logic_trace::ring_award(rider,1);
    }
    {
        core::logic_trace::Frame effect(0x823CBC50,0x82222224,object);
        core::logic_trace::speed_store(0x823CBD04,rider+1916,std::bit_cast<uint32_t>(.75725f),std::bit_cast<uint32_t>(.9259259f));
        core::logic_trace::speed_store(0x823CBD04,rider+1916,std::bit_cast<uint32_t>(.5f),std::bit_cast<uint32_t>(.75f));
        core::logic_trace::speed_store(0x823CBD04,object+1916,0,std::bit_cast<uint32_t>(1.f));
        core::logic_trace::Frame state(0x822AB3B0,0x8227E64C,component);
    }
    memory.store_scalar<uint64_t>(controller+88,std::bit_cast<uint64_t>(63000.0));
    {core::logic_trace::Frame state(0x822AB3B0,0x8227E64C,component);}
    std::ifstream in(argv[1]);std::vector<std::vector<std::string>> rows;
    for(std::string line;std::getline(in,line);) {
        std::istringstream stream(line);std::vector<std::string> cells;
        for(std::string cell;std::getline(stream,cell,',');)cells.push_back(cell);
        rows.push_back(cells);
    }
    assert(rows.size()==7); // header, scan, candidate, selected, ring, speed, state
    for(size_t i=2;i<rows.size();++i) {
        assert(rows[i].size()==rows[0].size());assert(rows[i][3]=="2");assert(rows[i][4]=="62117");
        assert(std::stoul(rows[i][11])==rider && std::stoul(rows[i][12])==component);
        for(unsigned j=0;j<7;++j)assert(std::stoul(rows[i][25+j])==100+j);
    }
    assert(rows[4][2]=="ring" && std::stoul(rows[4][10])==0x82326424 && std::stoul(rows[4][13])==object);
    assert(rows[4][19]=="10" && rows[4][20]=="11" && rows[4][21]=="1");
    assert(rows[5][2]=="speed" && std::stoul(rows[5][9])==0x823CBD04 && std::stoul(rows[5][10])==0x82222224);
    assert(std::stod(rows[5][23])>55.5 && std::stod(rows[5][23])<55.6);
    assert(rows[1][32]=="1" && rows[2][32]=="1");
    assert(rows[2][41]=="555" && rows[2][52]=="0.375");
    guest_thread=nullptr;
}
