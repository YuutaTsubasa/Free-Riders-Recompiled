// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime.h"
#include "achievement_hooks.h"
#include "mydata_ach.h"
#include <array>
#include <cstdarg>
#include <cstdio>
#include <iostream>
#define CHECK(x) do { if(!(x))throw std::runtime_error(std::string("line ")+std::to_string(__LINE__)+": " #x); } while(0)

PPC_FUNC(sub_8245E938);
PPC_FUNC(sub_8246F2B8);
PPC_FUNC(sub_82470AF8);
PPC_FUNC(sub_82460668);
PPC_FUNC(sub_8244D650);
PPC_FUNC(sub_82467DD0);
using namespace core::mydata_ach;
constexpr uint32_t page=0x100000, manager=0x101000, entries=0x102000, buttons=0x103000;
constexpr uint32_t root=0x104000, textures=0x105000, texture=0x106000;
constexpr uint32_t fonts=0x107000, banks=0x108000, bank=0x109000, font=0x10A000, table=0x10B000;
constexpr uint32_t glyphs=0x10C000, strings=0x10D000, title=0x10E000, detail=0x10F000;
constexpr uint32_t asset=0x110000, bundle=asset+0x1000, sections=0x114000;
constexpr uint32_t name_at=bundle+4+474*9+visual;
static uint32_t heap=0x200000;
static unsigned allocations=0, frees=0, requests=0, actions=0, pictures=0, button_updates=0;
static std::vector<std::string> logs;
static bool enabled=true, allocation_failure=false, build_throws=false, draw_throws=false, picture_throws=false;
static uint32_t drawn=0;
static uint32_t active_page=page;
static uint32_t word(uint32_t at) { return uint32_t(core::load(at,4)); }
static void put(uint32_t at,uint32_t value) { core::store(at,value,4); }
namespace core {
void diagnostic_log(const char* format,...) {
    char message[256]; va_list args; va_start(args,format);
    std::vsnprintf(message,sizeof(message),format,args); va_end(args); logs.emplace_back(message);
}
uint64_t load(uint32_t address,unsigned width) {
    uint8_t bytes[8]{}; guest_thread->memory->read(address,bytes,width);
    uint64_t value=0; for(unsigned i=0;i<width;++i)value=(value<<8)|bytes[i]; return value;
}
void store(uint32_t address,uint64_t value,unsigned width) {
    uint8_t bytes[8]{}; for(unsigned i=0;i<width;++i)bytes[i]=uint8_t(value>>((width-1-i)*8));
    guest_thread->memory->write(address,bytes,width);
}
bool mydata_ach::available() { return enabled; }
bool mydata_ach::open_menu() { if(!enabled)return false; ++requests; return true; }
}
PPC_FUNC(sub_82497D68) {
    if(allocation_failure) { ctx.r3.u64=0; return; }
    const uint32_t size=ctx.r3.u32, result=heap; heap+=(size+4095)&~4095u;
    guest_thread->memory->commit(result,size); ++allocations; ctx.r3.u64=result;
}
PPC_FUNC(sub_82497DF8) { CHECK(ctx.r3.u32==strings); ++frees; }
PPC_FUNC(sub_82457348) { CHECK(ctx.r3.u32==manager && ctx.r4.u32==0); ctx.r3.u64=active_page; }
PPC_FUNC(sub_824574D0) {
    CHECK(ctx.r3.u32==manager && ctx.r4.u32<2);
    const uint32_t slot=manager+128+ctx.r4.u32*4, button=word(slot);
    if(button) { put(button+308,word(button+308)&~1u); put(button+328,UINT32_MAX); put(button+324,0); }
    put(slot,0);
}
PPC_FUNC(core_original_sub_8245E938) {
    // Model the native record loop's clear/construct/layout contract; the wrapper must never append twice.
    if(build_throws)throw std::runtime_error("builder failed");
    const uint32_t count=word(record+4);
    CHECK(count==2 || count==3);
    put(page+300,entries); put(page+304,entries+count*8); put(page+308,entries+32);
    for(uint32_t i=0;i<count;++i) {
        const uint32_t button=buttons+i*576, row=record+36+i*20;
        put(entries+i*8,button); put(entries+i*8+4,0xAA00+i);
        put(button,0x821A8DB4); put(button+280,manager); put(button+284,page);
        put(button+288,word(row+8)); put(button+308,0x800020);
        put(button+312,word(row+4)); put(button+316,word(row)); put(button+556,i);
    }
    put(page+408,std::bit_cast<uint32_t>(-360.0f/count));
    ctx.r3.u64=0xAA; ctx.r4.u64=0xBB;
}
PPC_FUNC(core_original_sub_8246F2B8) {
    put(ctx.r3.u32+36,348); put(ctx.r3.u32+40,0); put(ctx.r3.u32+56,123);
    ctx.r3.u64=title;
}
PPC_FUNC(core_original_sub_82470AF8) {
    drawn=word(word(table+12)+native_description*4);
    if(draw_throws)throw std::runtime_error("draw failed");
    ctx.r3.u64=0xCC;
}
PPC_FUNC(core_original_sub_82460668) { ++actions; ctx.r3.u64=0xDD; }
PPC_FUNC(core_original_sub_8244D650) { ctx.r3.u64=0xEE; }
PPC_FUNC(core_original_sub_82467DD0) {
    const uint32_t button=ctx.r3.u32;
    ++button_updates;
    // Both native picture helpers test bit 0x400000 before any pool access, including animation.
    if(!(word(button+308)&suppress_picture)) {
        CHECK(word(root+120)-word(root+116)==474*4);
        const uint32_t index=word(button+288); CHECK(index<474);
        const uint32_t picture=word(word(root+116)+index*4); CHECK(picture && word(picture+36));
        ++pictures;
    }
    put(button+308,word(button+308)|0x8000); // Keep the original's state changes when restoring the skip bit.
    if(picture_throws)throw std::runtime_error("picture failed");
    ctx.r3.u64=0xEF;
}
static void setup() {
    auto& memory=*guest_thread->memory;
    memory.commit(page,0x10000); memory.commit(record,356); memory.commit(0x83E50000,0x4000);
    put(page,0x821A8EE0); put(page+336,page_id); put(page+316,manager);
    put(0x83E5312C,manager); put(0x83E52E20,root);
    put(root+116,textures); put(root+120,textures+474*4); put(textures+visual*4,texture); put(texture+36,123);
    memory.commit(asset,0x5000); put(sections+8,bundle-asset);
    core::store(bundle,474,2); core::store(bundle+2,1,2); put(bundle+4,0x2000);
    memory.write(name_at,icon_name.data(),icon_name.size());
    constexpr uint32_t data[]={4,2,0,0,1,0,0,0,0,19,0,101,1,0,20,0,103,1,0,9,8,7,6,5};
    for(uint32_t i=0;i<std::size(data);++i)put(record+i*4,data[i]);
    put(0x83E52EF8,fonts); put(fonts+4,banks); put(banks+4,bank); put(bank+4,font);
    put(font+16,table); put(font+8,glyphs); put(table+8,label); put(table+12,strings);
    put(table+16,strings+label*4); put(table+20,strings+label*4);
    for(uint32_t i=0;i<label;++i)put(strings+i*4,0x300000+i*4);
    put(glyphs,0x464F4E54); put(glyphs+4,0x44415446); put(glyphs+16,128);
    for(uint32_t i=0;i<128;++i) { core::store(glyphs+68+i*16,i,2); core::store(glyphs+70+i*16,1000+i,2); }
}
static void build(PPCContext& ctx,uint8_t* base,unsigned count) {
    ctx.r3.u64=page; sub_8245E938(ctx,base);
    CHECK(ctx.r3.u32==0xAA && ctx.r4.u32==0xBB);
    CHECK(word(record+4)==2 && word(record+76)==9 && word(record+92)==5);
    CHECK(word(page+304)-word(page+300)==count*8);
    CHECK(word(buttons+288)==101 && word(buttons+316)==19);
    CHECK(word(buttons+576+288)==103 && word(buttons+576+316)==20);
    if(count==3) {
        CHECK(word(buttons+1152+288)==visual && word(buttons+1152+316)==action && word(buttons+1152+556)==2);
        CHECK(std::bit_cast<float>(word(page+408))==-120.0f);
    }
}
static void check_text(uint32_t at,std::string_view text) {
    for(auto ch:text) { CHECK(word(at)==1000+uint8_t(ch)); at+=4; }
    CHECK(word(at)==0x01000000);
}
static void load_icon(PPCContext& ctx,uint8_t* base,uint32_t data=asset,uint32_t offsets=sections) {
    ctx.r3.u64=root; ctx.r4.u64=data; ctx.r5.u64=uint64_t(offsets)<<32;
    sub_8244D650(ctx,base); CHECK(ctx.r3.u32==0xEE); ctx.r5.u64=0;
}
static void picture(PPCContext& ctx,uint8_t* base,bool visible) {
    const unsigned before=pictures, updates=button_updates;
    ctx.r3.u64=buttons+1152; sub_82467DD0(ctx,base);
    CHECK(pictures==before+unsigned(visible) && button_updates==updates+1 && ctx.r3.u32==0xEF);
    CHECK(!(word(buttons+1152+308)&suppress_picture) && (word(buttons+1152+308)&0x8000));
}
static void title_and_detail(PPCContext& ctx,uint8_t* base,bool installed) {
    ctx.r3.u64=title; ctx.r4.u64=buttons+1152; sub_8246F2B8(ctx,base);
    CHECK(word(title+36)==(installed?label:unknown_label) && !word(title+40) && word(title+56)==0xAFC91);
    // Native 8246FE58/82470320 return before string lookup for 857 + null custom text.
    if(installed)CHECK(word(title+36)<word(table+8));
    drawn=0; put(detail+24,buttons+1152); ctx.r3.u64=detail; sub_82470AF8(ctx,base);
    CHECK(installed?drawn==word(word(table+12)+description*4):drawn==0);
}
int main() {
    try {
        GuestMemory memory; GuestThreadState state; state.memory=&memory; guest_thread=&state;
        PPCContext ctx{}; auto* base=memory.base(); setup();
        enabled=false; build(ctx,base,2); CHECK(!allocations); enabled=true;
        load_icon(ctx,base);
        put(page+336,4); build(ctx,base,2); put(page+336,page_id);
        put(page+320,16); build(ctx,base,2); put(page+320,0);
        put(page+316,manager+4); build(ctx,base,2); put(page+316,manager);
        core::store(glyphs+68+'A'*16,0,2); build(ctx,base,3); title_and_detail(ctx,base,false); picture(ctx,base,true);
        core::store(glyphs+68+'A'*16,'A',2);
        allocation_failure=true; build(ctx,base,3); build(ctx,base,3); title_and_detail(ctx,base,false);
        put(texture+36,0); build(ctx,base,3); picture(ctx,base,false); title_and_detail(ctx,base,false);
        CHECK(!allocations && logs.size()==2); allocation_failure=false;
        build(ctx,base,3); title_and_detail(ctx,base,true); picture(ctx,base,false);
        CHECK(allocations==1 && frees==1 && logs.size()==2);
        CHECK(logs[0]=="LIVE mydata_ach fallback reason=menu_font label=blank description=blank\n");
        CHECK(logs[1]=="LIVE mydata_ach fallback reason=a00_icon picture=blank\n");
        put(texture+36,123); picture(ctx,base,true);
        // Loss after a successful build is checked at draw time too; no invalid pool access.
        for(uint32_t end:{textures+visual*4,textures+473*4,textures-4,UINT32_MAX}) {
            put(root+120,end); build(ctx,base,3); picture(ctx,base,false); title_and_detail(ctx,base,true);
        }
        put(root+120,textures+474*4);
        for(uint32_t pointer:{0u,0x80000000u,UINT32_MAX}) {
            put(textures+visual*4,pointer); build(ctx,base,3); picture(ctx,base,false);
        }
        put(textures+visual*4,texture); picture(ctx,base,true);
        put(0x83E52E20,0); build(ctx,base,3); picture(ctx,base,false); put(0x83E52E20,root);
        put(root+116,0xFFFFFF00); build(ctx,base,3); picture(ctx,base,false); put(root+116,textures);
        // Names are bounded by the first data offset and must match exactly, including termination.
        core::store(name_at,'x',1); load_icon(ctx,base); build(ctx,base,3); picture(ctx,base,false);
        title_and_detail(ctx,base,true); core::store(name_at,'i',1);
        put(bundle+4,name_at-bundle+uint32_t(icon_name.size())); load_icon(ctx,base); picture(ctx,base,false);
        put(bundle+4,UINT32_MAX); load_icon(ctx,base); picture(ctx,base,false); put(bundle+4,0x2000);
        core::store(bundle,473,2); load_icon(ctx,base); picture(ctx,base,false); core::store(bundle,474,2);
        load_icon(ctx,base,UINT32_MAX); picture(ctx,base,false);
        load_icon(ctx,base,asset,UINT32_MAX); picture(ctx,base,false);
        load_icon(ctx,base); picture(ctx,base,true);
        put(textures+visual*4,texture+128); put(texture+128+36,123); picture(ctx,base,false);
        put(textures+visual*4,texture); picture(ctx,base,true);
        put(texture+36,0); picture_throws=true; ctx.r3.u64=buttons+1152;
        try { sub_82467DD0(ctx,base); CHECK(false); } catch(const std::runtime_error& e) { CHECK(std::string(e.what())=="picture failed"); }
        picture_throws=false; CHECK(!(word(buttons+1152+308)&suppress_picture));
        put(buttons+1152+308,word(buttons+1152+308)|suppress_picture);
        ctx.r3.u64=buttons+1152; sub_82467DD0(ctx,base); CHECK(word(buttons+1152+308)&suppress_picture);
        put(texture+36,123); build(ctx,base,3);
        // Unrelated buttons still reach the native picture path, even while our icon is unavailable.
        put(textures+101*4,texture); load_icon(ctx,base,0); ctx.r3.u64=buttons;
        const unsigned before=pictures; sub_82467DD0(ctx,base); CHECK(pictures==before+1); load_icon(ctx,base);
        const uint32_t installed_table=word(font+16); put(font+16,0);
        build(ctx,base,3); title_and_detail(ctx,base,false); put(font+16,installed_table);
        CHECK(logs.size()==2);
        const uint32_t list=word(table+12); CHECK(word(table+8)==903);
        for(uint32_t i=0;i<label;++i)CHECK(word(list+i*4)==0x300000+i*4);
        check_text(word(list+label*4),"Achievements"); check_text(word(list+description*4),"View achievements.");
        for(int i=0;i<8;++i)build(ctx,base,3);
        CHECK(allocations==1 && frees==1);
        build_throws=true; ctx.r3.u64=page;
        try { sub_8245E938(ctx,base); CHECK(false); } catch(const std::runtime_error& e) { CHECK(std::string(e.what())=="builder failed"); }
        build_throws=false; CHECK(word(record+4)==2 && word(record+76)==9 && word(record+92)==5);
        const uint32_t button=buttons+1152;
        ctx.r3.u64=title; ctx.r4.u64=button; sub_8246F2B8(ctx,base);
        CHECK(word(title+36)==label && !word(title+40) && word(title+56)==0xAFC91);
        ctx.r3.u64=title; ctx.r4.u64=buttons; sub_8246F2B8(ctx,base); CHECK(word(title+36)==348);
        put(detail+24,button); ctx.r3.u64=detail; sub_82470AF8(ctx,base);
        CHECK(drawn==word(list+description*4) && ctx.r3.u32==0xCC);
        CHECK(word(list+native_description*4)==0x300000+native_description*4);
        draw_throws=true; ctx.r3.u64=detail;
        try { sub_82470AF8(ctx,base); CHECK(false); } catch(const std::runtime_error& e) { CHECK(std::string(e.what())=="draw failed"); }
        draw_throws=false; CHECK(word(list+native_description*4)==0x300000+native_description*4);
        put(detail+24,buttons); ctx.r3.u64=detail; sub_82470AF8(ctx,base); CHECK(drawn==0x300000+native_description*4);
        put(manager+128,button); put(manager+132,buttons); put(button+308,0x800021);
        put(manager+488,0); put(page+420,2);
        put(texture+36,0); put(font+16,0); // Both fallbacks remain selectable and open the same overlay.
        ctx.r3.u64=manager; ctx.r4.u64=button; sub_82460668(ctx,base);
        CHECK(ctx.r3.u32==1 && requests==1 && !actions && !word(manager+128) && !word(manager+132));
        CHECK(word(button+308)==0x800020 && word(button+328)==UINT32_MAX && !word(button+324));
        CHECK(!word(manager+488) && word(page+420)==2 && !core::ach_hooks::take_sound());
        put(texture+36,123); put(font+16,installed_table);
        active_page=0; ctx.r3.u64=manager; ctx.r4.u64=button; sub_82460668(ctx,base); CHECK(requests==1 && !actions);
        active_page=page; ctx.r3.u64=manager; ctx.r4.u64=button; ctx.r5.u64=1; sub_82460668(ctx,base);
        CHECK(requests==1 && !actions); ctx.r5.u64=0;
        enabled=false; ctx.r3.u64=manager; ctx.r4.u64=button; sub_82460668(ctx,base);
        CHECK(requests==1 && !actions); // A stale custom command is still consumed if availability changes.
        enabled=true; core::ach_hooks::mydata_active=true;
        ctx.r3.u64=manager; ctx.r4.u64=buttons; sub_82460668(ctx,base); CHECK(!actions);
        core::ach_hooks::mydata_active=false;
        ctx.r3.u64=manager; ctx.r4.u64=buttons; sub_82460668(ctx,base); CHECK(actions==1);
        put(page+336,19); ctx.r3.u64=manager; ctx.r4.u64=button; sub_82460668(ctx,base); CHECK(actions==2);
        put(page+336,page_id); put(record,5); build(ctx,base,2); build(ctx,base,2); put(record,4);
        CHECK(logs.size()==3 && logs.back()=="LIVE mydata_ach unavailable reason=page_record\n");
        enabled=false; build(ctx,base,2); CHECK(word(table+8)==903);
        std::cout<<"mydata_ach passed\n"; return 0;
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
