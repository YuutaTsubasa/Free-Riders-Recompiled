// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic_trace.h"
#include "logic_trace_redirect.h"
#include "runtime.h"
#include "logic_rate_guest.h"
#include "diagnostics.h"
#include <bit>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include "logic_trace_entries.inc"

namespace core::logic_trace {
namespace {
Config config;
std::ofstream output;
std::mutex output_mutex;
uint64_t sequence=0;
thread_local Frame* current=nullptr;
bool readable(uint64_t a,unsigned bytes) {
    return a && a+bytes<=GuestMemory::size && guest_thread && guest_thread->memory->is_committed(uint32_t(a),bytes);
}
uint32_t word(uint32_t a) { return readable(a,4) ? uint32_t(core::load(a,4)) : 0; }
uint32_t find_rider(uint32_t address) {
    const auto manager=word(0x83E52FDC),first=word(manager+36),last=word(manager+40);
    if (!first || last<first || (last-first)%4 || last-first>64 || (last-first)/4>word(manager+20) || !readable(first,last-first)) return 0;
    for (uint32_t a=first;a<last;a+=4) {
        const auto rider=word(a);
        if (rider && (address==rider || address==rider+96 || address==rider+1916) && readable(rider,3328)) return rider;
    }
    return 0;
}
uint32_t source_object(uint32_t rider) {
    for (auto f=current;f;f=f->parent)
        if ((f->function==0x823263D0 || f->function==0x8232AD58 || f->function==0x82327B48 ||
             f->function==0x823CBC50 || f->function==0x823CBD60) && f->object!=rider && f->object!=rider+96)
            return f->object;
    return 0;
}
void row(const char* event,uint32_t pc,uint32_t caller,uint32_t rider,uint32_t object,
         uint32_t collider,uint32_t before,uint32_t after,uint32_t requested,double distance=0) {
    const auto race=word(0x83E52F8C),controller=word(race+80);
    if (!controller || !readable(controller,288) || word(controller+8)!=11) return;
    const double ms=std::bit_cast<double>(core::load(controller+88,8));
    if (!std::isfinite(ms) || !config.contains(ms/1000)) return;
    const auto component=rider ? rider+96 : 0;
    std::lock_guard lock(output_mutex);
    output<<"1,"<<++sequence<<','<<event<<','<<logic_rate()<<','<<std::setprecision(17)<<ms<<','
        <<word(0x83E53854)<<','<<word(0x83E5385C)<<','<<race<<','<<controller<<','
        <<pc<<','<<caller<<','<<rider<<','<<component<<','<<object<<','<<word(object)<<','<<collider;
    for (unsigned offset:{288u,292u,296u}) output<<','<<(rider ? std::bit_cast<float>(word(rider+offset)) : 0);
    output<<','<<before<<','<<after<<','<<requested<<','<<std::bit_cast<float>(before)*60.0<<','
        <<std::bit_cast<float>(after)*60.0<<','<<distance;
    for (unsigned offset:{1284u,1772u,1820u,1828u,1992u,1996u,2408u}) output<<','<<(component ? word(component+offset) : 0);
    const auto contact_owner=object && (std::string_view(event).starts_with("contact") || std::string_view(event)=="ring") ? word(word(object+192)) : 0;
    output<<','<<(readable(uint64_t(object)+219,1) ? core::load(object+219,1) : 0)
        <<','<<word(object+276)<<','<<word(contact_owner+160)<<','<<word(contact_owner+496)
        <<','<<word(collider+156)<<','<<word(collider+164)<<','<<word(rider+2208)
        <<','<<(current ? current->object : 0);
    output<<','<<contact_owner;
    for (unsigned offset:{80u,84u,88u,64u,68u,72u})
        output<<','<<(contact_owner ? std::bit_cast<float>(word(contact_owner+offset)) : 0);
    output<<','<<(contact_owner ? word(contact_owner+104) : 0)<<','<<(collider ? word(collider+104) : 0);
    for (unsigned offset:{80u,84u,88u,64u,68u,72u})
        output<<','<<(collider ? std::bit_cast<float>(word(collider+offset)) : 0);
    output<<'\n';
    output.flush();
    if (!output) throw std::runtime_error("CORE_LOGIC_TRACE write failed");
}
}
void initialize() {
    const auto value=std::getenv("CORE_LOGIC_TRACE");
    config=parse(value ? value : "");
    if (config.path.empty()) return;
    output.open(std::filesystem::path(config.path),std::ios::binary|std::ios::trunc);
    if (!output) throw std::runtime_error("cannot open CORE_LOGIC_TRACE file");
    output<<"schema,sequence,event,logic_rate,game_ms,raw68,raw76,race,controller,pc,caller,rider,component,object,object_vtable,collider,x,y,z,before_bits,after_bits,requested,before_units_s,after_units_s,contact_distance,p1284_bits,p1772_bits,p1820_bits,p1828_bits,p1992_bits,p1996_bits,p2408_bits,object_active_u8,object_state,contact_flags,contact_count,collider_type,collider_owner,rider_flags,entry_r3,contact_shape,object_x,object_y,object_z,sweep_x,sweep_y,sweep_z,shape_kind,collider_kind,collider_x,collider_y,collider_z,collider_sweep_x,collider_sweep_y,collider_sweep_z\n";
    output.flush();
    if (!output) throw std::runtime_error("cannot write CORE_LOGIC_TRACE header");
    install_redirects(logic_trace_entries);
    diagnostic_log("LOGIC_TRACE enabled file=%s functions=%zu speed_units_s=%.9g windows=%zu\n",
        config.path.c_str(),std::size(logic_trace_entries),config.speed,config.windows.size());
}
Frame::Frame(uint32_t function,uint32_t caller,uint32_t object):function(function),caller(caller),object(object),parent(current) {
    current=this;
    rider=find_rider(object);
    if (function==0x82280828 && rider) old_rings=word(rider+2180);
    if (function==0x822AB3B0 && rider) row("state",function,caller,rider,0,0,0,0,0);
    if (function==0x82326518) {
        const auto owner=word(word(object+192));
        const auto count=std::min(word(owner+496),10u);
        row("contact_scan",function,caller,0,object,0,0,0,0);
        for (unsigned i=0;i<count;++i) {
            const auto slot=owner+192+i*32,collider=word(slot+4),candidate=word(collider+164);
            row("contact_candidate",function,caller,find_rider(candidate),object,collider,
                word(collider+156),word(object+276),0,std::bit_cast<float>(word(slot)));
        }
    }
}
Frame::~Frame() { current=parent; }
void speed_store(uint32_t pc,uint32_t address,uint32_t before,uint32_t after) {
    const auto rider=find_rider(address);
    if (!rider || address!=rider+1916 || !std::isfinite(std::bit_cast<float>(after)) ||
        std::bit_cast<float>(after)*60.0<config.speed) return;
    row("speed",pc,current ? current->caller : 0,rider,source_object(rider),0,before,after,0);
}
void ring_award(uint32_t rider,uint32_t requested) {
    if (!current || !requested || find_rider(rider)!=rider) return;
    row("ring",0x822808F4,current->caller,rider,source_object(rider),0,current->old_rings,word(rider+2180),requested);
}
void contact(uint32_t object,uint32_t rider,uint32_t collider,double distance) {
    row("contact_selected",0x82326BA0,current ? current->caller : 0,find_rider(rider),object,collider,0,0,0,distance);
}
}
