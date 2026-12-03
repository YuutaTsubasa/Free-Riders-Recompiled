// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime.h"
#include "diagnostics.h"
#include "achievement_hooks.h"
#include "mydata_ach.h"
#include <array>
#include <mutex>

PPC_FUNC(core_original_sub_8245E938);
PPC_FUNC(core_original_sub_8246F2B8);
PPC_FUNC(core_original_sub_82470AF8);
PPC_FUNC(core_original_sub_82460668);
PPC_FUNC(core_original_sub_8244D650);
PPC_FUNC(core_original_sub_82467DD0);
PPC_FUNC(sub_82497D68);
PPC_FUNC(sub_82497DF8);
PPC_FUNC(sub_824574D0);
PPC_FUNC(sub_82457348);

namespace {
using namespace core::mydata_ach;
bool readable(uint64_t address,uint32_t bytes) {
    return address && address+bytes<=GuestMemory::size && guest_thread->memory->is_committed(uint32_t(address),bytes);
}
uint32_t word(uint32_t address) { return uint32_t(core::load(address,4)); }
enum Failure { page_record, a00_icon, menu_font };
void unavailable(Failure failure) {
    static std::array<std::once_flag,3> reported;
    constexpr const char* messages[]={"unavailable reason=page_record", "fallback reason=a00_icon picture=blank",
        "fallback reason=menu_font label=blank description=blank"};
    std::call_once(reported[failure],[&] { core::diagnostic_log("LIVE mydata_ach %s\n",messages[failure]); });
}
std::atomic<uint32_t> named_texture{0};
uint32_t call(PPCContext& ctx,uint8_t* base,PPCFunc* function,uint32_t a,uint32_t b=0) {
    const PPCContext saved=ctx;
    ctx.r3.u64=a; ctx.r4.u64=b;
    uint32_t result;
    try { function(ctx,base); result=ctx.r3.u32; }
    catch(...) { ctx=saved; throw; }
    ctx=saved; return result;
}
bool mydata_page(uint32_t page) {
    return readable(page,492) && word(page)==0x821A8EE0 && word(page+336)==page_id &&
        !(word(page+320)&16) && readable(0x83E5312C,4) && word(page+316)==word(0x83E5312C);
}
bool our_button(uint32_t button) {
    if(!readable(button,576) || word(button)!=0x821A8DB4 || word(button+288)!=visual ||
       word(button+312)!=0 || word(button+316)!=action)return false;
    const uint32_t page=word(button+284);
    if(!mydata_page(page) || word(button+280)!=word(page+316))return false;
    const uint32_t begin=word(page+300), end=word(page+304);
    if(end<begin || end-begin>64*8 || (end-begin)%8 || !readable(begin,end-begin))return false;
    for(uint32_t at=begin;at<end;at+=8)if(word(at)==button)return true;
    return false;
}
uint32_t icon_texture() {
    const uint32_t root=readable(0x83E52E20,4)?word(0x83E52E20):0;
    if(!readable(root,128))return 0;
    const uint32_t begin=word(root+116), end=word(root+120);
    // Resource 53000's section 2 is the complete a00 pointer pool, loaded by 8244D650 / 82224FE0.
    if(end<begin || end-begin!=474*4 || !readable(begin,474*4))return 0;
    const uint32_t texture=word(begin+visual*4);
    return readable(texture,40) && word(texture+36)?texture:0;
}
bool icon_ready() { const uint32_t texture=icon_texture(); return texture && texture==named_texture.load(); }
bool icon_named(uint32_t asset,uint32_t sections) {
    if(!readable(sections,12))return false;
    const uint64_t bundle=uint64_t(asset)+word(sections+8);
    constexpr uint32_t names_offset=4+474*9;
    if(!asset || !readable(bundle,names_offset) || core::load(uint32_t(bundle),2)!=474 ||
       core::load(uint32_t(bundle)+2,2)!=1)return false;
    const uint32_t first=word(uint32_t(bundle)+4);
    // shortcut: name tables over 64 KiB stay blank; re-audit this bound if a00's layout changes.
    if(first<names_offset || first>65536 || !readable(bundle,first))return false;
    uint64_t name=bundle+names_offset, end=bundle+first;
    for(uint32_t slot=0;slot<=visual;++slot) {
        const uint64_t start=name;
        while(name<end && core::load(uint32_t(name),1))++name;
        if(name==end)return false;
        if(slot==visual) {
            if(name-start!=icon_name.size())return false;
            for(size_t i=0;i<icon_name.size();++i)
                if(core::load(uint32_t(start+i),1)!=uint8_t(icon_name[i]))return false;
            return true;
        }
        ++name;
    }
    return false;
}
uint32_t font_table() {
    const uint32_t manager=readable(0x83E52EF8,4)?word(0x83E52EF8):0;
    const uint32_t banks=readable(manager,8)?word(manager+4):0;
    const uint32_t bank=readable(banks,8)?word(banks+4):0;
    const uint32_t font=readable(bank,8)?word(bank+4):0;
    return readable(font,24)?font:0;
}
uint32_t strings() {
    const uint32_t font=font_table(), table=font?word(font+16):0;
    if(!readable(table,24) || word(table+8)!=description+1)return 0;
    const uint32_t begin=word(table+12), text=begin+(description+1)*4;
    if(!readable(begin,(description+1+label_text.size()+description_text.size()+2)*4) ||
       word(table+16)!=text || word(begin+label*4)!=text ||
       word(begin+description*4)!=text+(label_text.size()+1)*4)return 0;
    return begin;
}
bool install_labels(PPCContext& ctx,uint8_t* base) {
    if(strings())return true;
    const uint32_t font=font_table(), table=font?word(font+16):0, glyphs=font?word(font+8):0;
    if(!readable(table,24) || !readable(glyphs,68) || word(table+8)!=label)return false;
    const uint32_t begin=word(table+12), count=word(glyphs+16);
    if(!readable(begin,label*4) || word(table+16)!=begin+label*4 ||
       word(glyphs)!=0x464F4E54 || word(glyphs+4)!=0x44415446 || count>65535 ||
       !readable(glyphs,68+count*16))return false;
    std::array<uint32_t,label_text.size()+description_text.size()+2> tokens{};
    size_t index=0;
    for(const auto text:{label_text,description_text}) {
        for(const auto ch:text) {
            bool found=false;
            for(uint32_t g=0;g<count;++g) {
                const uint32_t entry=glyphs+68+g*16;
                if(core::load(entry,2)==uint8_t(ch)) {
                    tokens[index++]=uint32_t(core::load(entry+2,2)); found=true; break;
                }
            }
            if(!found)return false;
        }
        tokens[index++]=0x01000000;
    }
    const uint32_t replacement=call(ctx,base,sub_82497D68,uint32_t((description+1+tokens.size())*4));
    if(!replacement)return false;
    std::array<uint8_t,label*4> old{};
    guest_thread->memory->read(begin,old.data(),old.size());
    guest_thread->memory->write(replacement,old.data(),old.size());
    const uint32_t text=replacement+(description+1)*4;
    for(uint32_t i=0;i<tokens.size();++i)core::store(text+i*4,tokens[i],4);
    core::store(replacement+label*4,text,4);
    core::store(replacement+description*4,text+(label_text.size()+1)*4,4);
    // The native string vector owns this allocation, including both appended token streams.
    core::store(table+12,replacement,4); core::store(table+16,text,4); core::store(table+20,text,4);
    core::store(table+8,description+1,4);
    call(ctx,base,sub_82497DF8,begin);
    return true;
}
bool stock_record() {
    constexpr std::array<uint32_t,19> expected={4,2,0,0,1,0,0,0,0,19,0,101,1,0,20,0,103,1,0};
    if(!readable(record,96))return false;
    for(uint32_t i=0;i<expected.size();++i)if(word(record+i*4)!=expected[i])return false;
    return true;
}
}

PPC_FUNC(sub_8245E938) {
    if(!mydata_page(ctx.r3.u32) || !core::mydata_ach::available()) {
        core_original_sub_8245E938(ctx,base); return;
    }
    if(!stock_record()) { unavailable(page_record); core_original_sub_8245E938(ctx,base); return; }
    if(!icon_ready())unavailable(a00_icon);
    if(!install_labels(ctx,base))unavailable(menu_font);
    std::array<uint32_t,5> saved{};
    constexpr std::array<uint32_t,5> entry={action,0,visual,1,0};
    for(uint32_t i=0;i<5;++i) { saved[i]=word(record+76+i*4); core::store(record+76+i*4,entry[i],4); }
    core::store(record+4,3,4);
    const auto restore=[&] {
        core::store(record+4,2,4);
        for(uint32_t i=0;i<5;++i)core::store(record+76+i*4,saved[i],4);
    };
    // Borrow the record only during this UI-thread rebuild; the original clears, constructs and lays out all three.
    try { core_original_sub_8245E938(ctx,base); }
    catch(...) { restore(); throw; }
    restore();
}
PPC_FUNC(sub_8246F2B8) {
    const uint32_t object=ctx.r3.u32, button=ctx.r4.u32;
    core_original_sub_8246F2B8(ctx,base);
    if(!our_button(button) || !readable(object,72))return;
    const bool installed=strings()!=0;
    if(!installed)unavailable(menu_font);
    // 857 with no custom text skips both title preparation's unchecked lookup and drawing.
    core::store(object+36,installed?label:unknown_label,4); core::store(object+40,0,4);
    core::store(object+56,0xAFC91,4); // Native no-voice sentinel: do not announce the Grand Prix icon's name.
}
PPC_FUNC(sub_82470AF8) {
    const uint32_t object=ctx.r3.u32;
    if(!readable(object,240) || !our_button(word(object+24))) { core_original_sub_82470AF8(ctx,base); return; }
    const uint32_t begin=strings();
    if(!begin) { unavailable(menu_font); return; }
    const uint32_t slot=begin+native_description*4, saved=word(slot);
    // Both native measurement and drawing resolve this string during the same UI-thread call.
    core::store(slot,word(begin+description*4),4);
    try { core_original_sub_82470AF8(ctx,base); }
    catch(...) { core::store(slot,saved,4); throw; }
    core::store(slot,saved,4);
}
PPC_FUNC(sub_8244D650) {
    named_texture=0;
    const bool named=icon_named(ctx.r4.u32,uint32_t(ctx.r5.u64>>32));
    core_original_sub_8244D650(ctx,base);
    if(named)named_texture=icon_texture();
}
PPC_FUNC(sub_82467DD0) {
    const uint32_t button=ctx.r3.u32;
    if(!our_button(button) || icon_ready()) { core_original_sub_82467DD0(ctx,base); return; }
    unavailable(a00_icon);
    const uint32_t saved=word(button+308)&suppress_picture;
    // Both picture paths (82464F40 / 824662A0) skip this bit before accessing textures.
    core::store(button+308,word(button+308)|suppress_picture,4);
    const auto restore=[&] { core::store(button+308,(word(button+308)&~suppress_picture)|saved,4); };
    try { core_original_sub_82467DD0(ctx,base); }
    catch(...) { restore(); throw; }
    restore();
}
PPC_FUNC(sub_82460668) {
    const uint32_t manager=ctx.r3.u32, button=ctx.r4.u32;
    if(core::ach_hooks::mydata_active.load(std::memory_order_acquire)) { ctx.r3.u64=1; return; }
    if(!our_button(button) || manager!=word(button+280)) {
        core_original_sub_82460668(ctx,base); return;
    }
    const bool active=ctx.r5.u32==0 && readable(manager,504) &&
        call(ctx,base,sub_82457348,manager,0)==word(button+284);
    if(active)for(uint32_t player=0;player<2;++player)
        call(ctx,base,sub_824574D0,manager,player);
    // Consume our command before the guest can enqueue navigation, confirm animation or sound.
    if(active)core::mydata_ach::open_menu();
    ctx.r3.u64=1;
}
