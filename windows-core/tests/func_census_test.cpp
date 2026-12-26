// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic_rate.h"
#include "runtime.h"
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

static std::vector<std::string> messages;
namespace core {
void diagnostic_log(const char* format,...) {
    char text[1024];va_list args;va_start(args,format);std::vsnprintf(text,sizeof(text),format,args);va_end(args);
    messages.emplace_back(text);
}
[[noreturn]] void unsupported(uint32_t,const char* message) {throw std::runtime_error(message);}
}
// Real vendor prologue, including declarations/gotos inserted by the localization/rewrite passes.
PPC_FUNC(sub_823F5880) {
    PPC_FUNC_PROLOGUE();
    PPCRegister r11{};
    const auto logic_rate_state=core::logic_rate_snapshot<0>();
    if(logic_rate_state.rate==1)goto done;
    r11.u32=1;
done:
    ctx.r3=r11;
}
PPC_FUNC(core_original_sub_823F5880) {PPC_FUNC_PROLOGUE();sub_823F5880(ctx,base);}

static std::string read(const char* path) {
    std::ifstream file(path,std::ios::binary);return {std::istreambuf_iterator<char>(file),{}};
}
int main(int argc,char** argv) {
    assert(argc>=2);
    const char* path=argv[1];
    assert(_putenv_s("CORE_FUNC_CENSUS",path)==0);
    using namespace core::census;
    const auto a=register_function("sub_80000001"),b=register_function("named_function");
    const Race race{0x1000,7,2,1,4,3};
    if(argc==3) {step(race,true);hit(a);present();return 0;} // Normal atexit flush; also tests appending to prior runs.
    const auto z=register_function("sub_00000000");
    std::remove(path);
    hit(a);step(race,false);hit(a);present();finish_race();
    auto native=race;native.rate=1;step(native,true);hit(a);present();finish_race();
    assert(read(path).find("sub_80000001")==std::string::npos);
    step(race,true);hit(a);hit(a);hit(b);hit(z);
    step(race,true);hit(a);
    step(race,true);hit(a);present();
    step(race,false);hit(a);present(); // Paused clock/Present count nothing.
    step(race,true);hit(b);present();
    finish_race();
    auto csv=read(path);
    assert(csv.starts_with("race_index,course,kind,variant,mode,rate,total_steps,total_frames,name,address,calls,steps_hit,frames_hit,max_calls_in_one_step\n"));
    assert(csv.find("1,7,2,1,4,3,4,2,sub_80000001,0x80000001,4,3,1,2\n")!=std::string::npos);
    assert(csv.find("1,7,2,1,4,3,4,2,named_function,,2,2,2,1\n")!=std::string::npos);
    assert(csv.find("1,7,2,1,4,3,4,2,sub_00000000,0x00000000,1,1,1,1\n")!=std::string::npos);
    assert(messages.size()==1);
    step(race,true);
    std::vector<std::thread> workers;
    for(unsigned i=0;i<4;++i)workers.emplace_back([&]{for(unsigned j=0;j<10000;++j)hit(a);});
    for(auto& worker:workers)worker.join();
    present();present(); // Each advancing Present counts, even with no new calls between them.
    step({0x2000,8,0,0,1,4},true); // Object replacement flushes and resets.
    csv=read(path);
    assert(csv.find("2,7,2,1,4,3,1,2,sub_80000001,0x80000001,40000,1,1,40000\n")!=std::string::npos);
    alignas(32) uint8_t base[32]{};PPCContext ctx{};
    core_original_sub_823F5880(ctx,base);
    present();hit(b); // A partial final frame is excluded from frames_hit and total_frames.
    finish_race();csv=read(path);
    assert(csv.find("3,8,0,0,1,4,1,1,sub_823F5880,0x823F5880,1,1,1,1\n")!=std::string::npos);
    assert(csv.find("3,8,0,0,1,4,1,1,core_original_sub_823F5880,0x823F5880,1,1,1,1\n")!=std::string::npos);
    assert(csv.find("3,8,0,0,1,4,1,1,named_function,,1,1,0,1\n")!=std::string::npos);
    finish_race();assert(read(path)==csv && messages.size()==3);
    const auto count=messages.size();
    core::logic_rate_guard(0x82370C94,"logic-rate boarding filter callback changed");
    core::logic_rate_guard(0x82370C94,"logic-rate boarding filter callback changed");
    core::logic_rate_guard(0x82370714,"logic-rate boarding callback changed");
    assert(messages.size()==count+2);
    bool threw=false;
    try {core::logic_rate_guard(0x82370C94,"unmapped switch target");}catch(const std::runtime_error&){threw=true;}
    assert(threw);
    core::LogicRateEpoch epoch;
    core::LogicRateObservation v{1,2,8,true,false,true};
    epoch.publish(v,3,false,{});const auto generation=epoch.generation;
    epoch.publish(v,3,false,{});assert(epoch.generation==generation+1 && epoch.steps==1 && epoch.selected==3);
    v.phase=10;epoch.publish(v,3,false,{});v.phase=1;epoch.publish(v,3,false,{});
    assert(!epoch.latched && !epoch.active && epoch.generation==generation+2);
    assert(messages.size()==count+2); // Retry is a lifecycle transition, not a suppressed guard failure.
    for(unsigned i=5;i<capacity;++i)assert(register_function("capacity_probe")==i);
    threw=false;try {register_function("overflow");}catch(const std::runtime_error&){threw=true;}assert(threw);
    shutdown();step(race,true);hit(a);present();assert(read(path)==csv);
    std::puts("func_census_test: counters, concurrency, reset, CSV, prologues and ON guards passed");
}
