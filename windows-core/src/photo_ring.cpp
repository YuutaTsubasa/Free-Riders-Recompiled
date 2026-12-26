// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime.h"
#include "diagnostics.h"
#include "photo_mode.h"
#include "photo_ring.h"
#include <array>
#include <mutex>
#include <set>
#include <string>

PPC_FUNC(core_original_sub_82405B08);
PPC_FUNC(core_original_sub_823F5880);
PPC_FUNC(core_original_sub_823F3D18);
PPC_FUNC(core_original_sub_823F55D0);
PPC_FUNC(core_original_sub_823F4AF8);
PPC_FUNC(core_original_sub_82272358);
PPC_FUNC(core_original_sub_823F2880);
PPC_FUNC(core_original_sub_823F2318);
PPC_FUNC(core_original_sub_8223CE58);
PPC_FUNC(sub_823EE558);
PPC_FUNC(sub_824A7858);
PPC_FUNC(sub_82497D68);
PPC_FUNC(sub_82497DF8);

core::photo_ring::IconAsset core::photo_ring::icon_asset;

namespace {
using namespace core::photo_ring;
bool readable(uint32_t address,uint32_t bytes) {
    return address && uint64_t(address)+bytes<=GuestMemory::size && guest_thread->memory->is_committed(address,bytes);
}
uint32_t word(uint32_t address) { return uint32_t(core::load(address,4)); }
struct IconPool { uint32_t root=0, list=0, array=0, visual=0; };
std::mutex icon_mutex;
IconPool icon_pool;
IconPool logged_pool;
struct LoadedPool { uint32_t root=0, list=0, array=0, count=0; };
LoadedPool loaded_pool;
thread_local bool blank_enlarged=false;
uint32_t race_root() { return readable(0x83E52FA0,4)?word(0x83E52FA0):0; }
uint32_t texture_count(uint32_t resource) {
    // 82224F50..82224F80 redirects to the current ST bundle without updating the array cookie/count.
    const uint32_t loader=readable(0x83E52F94,4)?word(0x83E52F94):0;
    uint64_t bundle=0;
    if(readable(loader,20) && word(loader+4)) {
        const uint32_t data=word(loader+4), offsets=word(loader+8), index=word(loader+16);
        if(!readable(data,8) || word(data)!=0x70615354 || index>=word(data+4) ||
           uint64_t(offsets)+uint64_t(index)*4+4>GuestMemory::size || !readable(offsets+index*4,4))return 0;
        bundle=uint64_t(data)+word(offsets+index*4);
    } else if(readable(resource,12) && readable(word(resource+8),4)) {
        bundle=uint64_t(word(resource+4))+word(word(resource+8));
    }
    return bundle<=UINT32_MAX && readable(uint32_t(bundle),4) && core::load(uint32_t(bundle)+2,2)<=1 ?
        uint32_t(core::load(uint32_t(bundle),2)):0;
}
void unavailable(const char* reason,uint32_t root,uint32_t resource) {
    const uint32_t list=readable(root,204)?word(root+200):0;
    const int64_t count=readable(list,8)?int64_t(word(list+4)):-1;
    static std::set<std::string> reported;
    std::lock_guard lock(icon_mutex);
    if(reported.insert(reason).second)
        core::diagnostic_log("LIVE photo_mode unavailable reason=%s list=0x%08X count=%lld resource=%u\n",
            reason,list,static_cast<long long>(count),resource);
}
uint32_t icon_visual() {
    IconPool pool;
    { std::lock_guard lock(icon_mutex); pool=icon_pool; }
    if(!pool.array || race_root()!=pool.root || !readable(pool.root,204) || word(pool.root+200)!=pool.list ||
       !readable(pool.list,8) || word(pool.list)!=pool.array || word(pool.list+4)!=pool.visual+1 ||
       !readable(pool.array-4,4+(pool.visual+1)*40) || word(pool.array-4)!=pool.visual+1 ||
       !word(pool.array+pool.visual*40+36))return UINT32_MAX;
    return pool.visual;
}
uint32_t call(PPCContext& ctx,uint8_t* base,PPCFunc* function,uint32_t a,uint32_t b=0,uint32_t c=0) {
    const PPCContext saved=ctx;
    ctx.r3.u64=a; ctx.r4.u64=b; ctx.r5.u64=c;
    uint32_t result;
    try { function(ctx,base); result=ctx.r3.u32; }
    catch(...) { ctx=saved; throw; }
    ctx=saved; return result;
}
uint32_t method(PPCContext& ctx,uint8_t* base,uint32_t object,uint32_t offset) {
    const PPCContext saved=ctx;
    ctx.r3.u64=object;
    uint32_t result;
    try { core::call_indirect(ctx,base,word(word(object)+offset)); result=ctx.r3.u32; }
    catch(...) { ctx=saved; throw; }
    ctx=saved; return result;
}
uint32_t pause_owner(uint32_t ring) {
    if(!readable(0x83E52F8C,4) || !readable(ring,1184))return 0;
    const uint32_t race=word(0x83E52F8C);
    if(!readable(race,164))return 0;
    const uint32_t controller=word(race+80);
    if(!readable(controller,2092))return 0;
    const uint32_t pause=word(controller+2088);
    return readable(pause,128) && word(pause)==0x8219FB3C && word(pause+124)==ring ? pause : 0;
}
uint32_t pause_for(PPCContext& ctx,uint8_t* base,uint32_t ring) {
    const uint32_t pause=pause_owner(ring);
    if(!pause || word(ring+1144)!=0 || !core::load(pause+123,1))return 0;
    const uint32_t views=readable(0x83E52F5C,4)?word(0x83E52F5C):0;
    if(!readable(views,160) || word(views+152)!=1 || word(views+156)!=1)return 0;
    const uint32_t controller=word(word(0x83E52F8C)+80);
    if(!readable(word(controller),56) || !word(word(controller)+52))return 0;
    return (method(ctx,base,controller,52)&255)?0:pause;
}
uint32_t photo_button(uint32_t ring) {
    if(!readable(ring,1184))return 0;
    const uint32_t begin=word(ring+832), end=word(ring+836), count=word(ring+1136);
    // 823F3EE8 appends the fixed arrow without incrementing the rotating-button count.
    if(count>64 || end<begin || (uint64_t(count)+1)*8!=end-begin || !readable(begin,end-begin))return 0;
    for(uint32_t at=begin;at<end;at+=8) {
        const uint32_t button=word(at);
        if(readable(button,320) && word(button+8)==ring && word(button+304)==action &&
           word(button+308)==0 && word(button+300)==0)return button;
    }
    return 0;
}
void release_hands(uint32_t ring) {
    for(uint32_t offset: {64u,68u}) {
        const uint32_t button=word(ring+offset);
        if(readable(button,320))core::store(button+280,0,4);
        core::store(ring+offset,0,4);
    }
}
void request(PPCContext& ctx,uint8_t* base,uint32_t pause,uint32_t ring) {
    const bool enter=pause_for(ctx,base,ring)==pause && photo_button(ring);
    core::store(pause+120,0,1);
    core::store(pause+108,8,4);
    release_hands(ring);
    if(enter)core::photo_mode_request_enter();
}
bool install_label(PPCContext& ctx,uint8_t* base) {
    // 82211440's services +72 -> bank 3 -> font +16 -> parsed FONTSTLB.
    const uint32_t manager=readable(0x83E52EF8,4)?word(0x83E52EF8):0;
    if(!readable(manager,8))return false;
    const uint32_t banks=word(manager+4);
    if(!readable(banks,16))return false;
    const uint32_t bank=word(banks+12);
    if(!readable(bank,8))return false;
    const uint32_t font=word(bank+4);
    if(!readable(font,24))return false;
    const uint32_t table=word(font+16), glyphs=word(font+8);
    if(!readable(table,24) || !readable(glyphs,68))return false;
    const uint32_t begin=word(table+12), count=word(table+8);
    if(count==41 && readable(begin,41*4)) {
        const uint32_t text=word(begin+label*4);
        return text==begin+41*4 && readable(text,44) && word(text+40)==0x01000000;
    }
    if(count!=39 || !readable(begin,count*4) || word(table+16)!=begin+count*4)return false;
    const uint32_t glyph_count=word(glyphs+16);
    if(word(glyphs)!=0x464F4E54 || word(glyphs+4)!=0x44415446 || glyph_count>65535 ||
       !readable(glyphs,56+glyph_count*16))return false;
    std::array<uint32_t,11> tokens{};
    for(size_t i=0;i<label_text.size();++i) {
        bool found=false;
        for(uint32_t g=0;g<glyph_count;++g) {
            const uint32_t entry=glyphs+68+g*16;
            if(core::load(entry,2)==uint8_t(label_text[i])) {
                tokens[i]=uint32_t(core::load(entry+2,2)); found=true; break;
            }
        }
        if(!found)return false;
    }
    tokens.back()=0x01000000;
    const uint32_t replacement=call(ctx,base,sub_82497D68,41*4+44);
    if(!replacement)return false;
    // The vector owns this one allocation, including the appended token stream; its destructor frees it normally.
    auto& memory=*guest_thread->memory;
    std::array<uint8_t,39*4> old{};
    memory.read(begin,old.data(),old.size()); memory.write(replacement,old.data(),old.size());
    const uint32_t text=replacement+41*4;
    for(uint32_t i=0;i<tokens.size();++i)core::store(text+i*4,tokens[i],4);
    core::store(replacement+39*4,text+40,4);
    core::store(replacement+label*4,text,4);
    core::store(table+12,replacement,4);
    core::store(table+16,replacement+41*4,4);
    core::store(table+20,replacement+41*4,4);
    core::store(table+8,41,4);
    call(ctx,base,sub_82497DF8,begin);
    return true;
}
void load_icon(PPCContext& ctx,uint8_t* base,uint32_t root,uint32_t resource) {
    uint32_t allocation=0, buffer=0, wrapper=0;
    try {
        if(!readable(root,204))throw std::runtime_error("missing race textures");
        const uint32_t list=word(root+200);
        if(!readable(list,8))throw std::runtime_error("missing race texture list");
        const uint32_t count=word(list+4);
        // Validate the pool used by the ring, not an earlier resource-loader return.
        if(!count || count>65535)throw std::runtime_error("invalid race texture count");
        const uint32_t old=word(list);
        if(old<4 || !readable(old-4,4+count*40) || word(old-4)!=count)throw std::runtime_error("invalid race texture array");
        uint32_t textures=count;
        {
            std::lock_guard lock(icon_mutex);
            if(loaded_pool.root==root && loaded_pool.list==list && loaded_pool.array==old && loaded_pool.count)
                textures=loaded_pool.count;
        }
        if(textures>count)throw std::runtime_error("invalid loaded texture count");
        for(uint32_t i=0;i<textures;++i)
            if(!word(old+i*40+36))throw std::runtime_error("incomplete race texture pool");
        for(uint32_t i=textures;i<count;++i)
            if(word(old+i*40+36))throw std::runtime_error("unexpected race texture tail");
        const auto dds=icon_asset.bytes();
        buffer=call(ctx,base,sub_82497D68,uint32_t(dds.size()));
        allocation=call(ctx,base,sub_82497D68,4+(count+1)*40);
        if(!buffer || !allocation)throw std::runtime_error("photo texture allocation failed");
        guest_thread->memory->write(buffer,dds.data(),dds.size());
        wrapper=allocation+4+count*40;
        call(ctx,base,sub_823EE558,wrapper);
        const PPCContext saved=ctx;
        ctx.r3.u64=wrapper; ctx.r4.u64=buffer; ctx.r5.u64=dds.size(); ctx.r6.u64=0;
        try { core::call_indirect(ctx,base,word(word(wrapper)+4)); }
        catch(...) { ctx=saved; throw; }
        ctx=saved;
        if(!word(wrapper+36))throw std::runtime_error("photo texture creation failed");
        std::vector<uint8_t> originals(count*40);
        guest_thread->memory->read(old,originals.data(),originals.size());
        guest_thread->memory->write(allocation+4,originals.data(),originals.size());
        core::store(allocation,count+1,4);
        core::store(list,allocation+4,4); core::store(list+4,count+1,4);
        {
            std::lock_guard lock(icon_mutex);
            icon_pool={root,list,allocation+4,count};
            if(logged_pool.root==root && logged_pool.list==list && logged_pool.array==old)logged_pool=icon_pool;
        }
        allocation=0; wrapper=0;
        // Move the existing wrappers without releasing their texture handles; the new array cookie owns them all.
        call(ctx,base,sub_82497DF8,old-4);
    } catch(const std::exception& error) {
        unavailable(error.what(),root,resource);
    }
    if(wrapper)call(ctx,base,sub_824A7858,wrapper);
    if(allocation)call(ctx,base,sub_82497DF8,allocation);
    if(buffer)call(ctx,base,sub_82497DF8,buffer);
}
}

bool core::photo_ring::cancel_pause(PPCContext& ctx,uint8_t* base,bool start,bool photo_active) {
    const uint32_t race=readable(0x83E52F8C,4)?word(0x83E52F8C):0;
    const uint32_t controller=readable(race,84)?word(race+80):0;
    const uint32_t pause=readable(controller,2092)?word(controller+2088):0;
    const uint32_t ring=readable(pause,128)?word(pause+124):0;
    const bool owned=pause && pause_owner(ring)==pause && core::load(pause+123,1);
    static uint32_t previous_pause=0;
    static bool held=false;
    const bool edge=start && !held && owned && previous_pause==pause;
    held=start;previous_pause=owned?pause:0;
    if(!edge || photo_active || word(pause+20)!=3 || word(ring+1140)!=1 || word(ring+1144)!=0 ||
       !(word(ring+100)&1) || core::load(pause+120,1) || core::load(pause+121,1))return false;
    const uint32_t dialog=readable(0x83E52F7C,4)?word(0x83E52F7C):0;
    if(!readable(dialog,16) || word(dialog+12)!=0 || !readable(word(controller),60) ||
       !word(word(controller)+52) || (method(ctx,base,controller,52)&255))return false;
    const uint32_t begin=word(ring+832),end=word(ring+836),count=word(ring+1136);
    if(!count || count>64 || end<begin || (uint64_t(count)+1)*8!=end-begin || !readable(begin,end-begin))return false;
    for(uint32_t at=begin;at<end;at+=8) {
        const uint32_t button=word(at);
        // 823F6018 builds Cancel (source 1, visual 8, action 7); use the same activation as its A confirmation.
        if(!readable(button,320) || word(button+8)!=ring || word(button+308)!=1 ||
           word(button+272)!=8 || word(button+304)!=7 || word(button+300)!=0)continue;
        call(ctx,base,core_original_sub_823F4AF8,ring,0,button);
        core::diagnostic_log("LIVE pause cancel source=start_or_b\n");
        return true;
    }
    return false;
}

PPC_FUNC(sub_82405B08) {
    const uint32_t root=ctx.r3.u32, resource=ctx.r4.u32;
    const uint32_t resource_id=readable(resource,4)?word(resource):0;
    const uint32_t count=resource_id==50000?texture_count(resource):0;
    // A 50000 construction starts a new lifetime even when all guest addresses are reused.
    if(resource_id==50000) { std::lock_guard lock(icon_mutex); icon_pool={}; logged_pool={}; loaded_pool={}; }
    core_original_sub_82405B08(ctx,base);
    if(resource_id==50000 && readable(root,204)) {
        const uint32_t list=word(root+200);
        if(readable(list,8)) {
            std::lock_guard lock(icon_mutex);
            loaded_pool={root,list,word(list),count};
        }
    }
}
// U1: 823F5F40 adds Kinect Guide (visual 9, source 1, action 7) to every ring sub_823F5880 builds. The race pause
// ring with one view turns that slot into Photo Mode (below); everywhere else (the results ring, split-screen pause)
// the button is not added, so the ring closes up instead of leaving a gap.
PPC_FUNC(sub_823F3D18) {
    if(ctx.lr==0x823F5F70 && ctx.r4.u32==9 && ctx.r5.u32==1 && ctx.r6.u32==7) {
        const uint32_t race=readable(0x83E52F8C,4)?word(0x83E52F8C):0;
        const uint32_t controller=readable(race,84)?word(race+80):0;
        const uint32_t views=readable(0x83E52F5C,4)?word(0x83E52F5C):0;
        const bool single=readable(views,160) && word(views+152)==1 && word(views+156)==1;
        const bool pause=readable(controller,4) && readable(word(controller),56) && word(word(controller)+52) &&
            !(method(ctx,base,controller,52)&255);
        if(!(pause && single)) {
            static bool logged=false;
            if(!logged){logged=true;core::diagnostic_log("LIVE ring kinect_guide removed pause=%u single=%u\n",unsigned(pause),unsigned(single));}
            return;
        }
    }
    core_original_sub_823F3D18(ctx,base);
}
PPC_FUNC(sub_823F5880) {
    const uint32_t ring=ctx.r3.u32, race=ctx.r4.u32;
    core_original_sub_823F5880(ctx,base);
    if(!readable(0x83E52F8C,4) || race!=word(0x83E52F8C) || !pause_for(ctx,base,ring))return;
    const uint32_t begin=word(ring+832), end=word(ring+836), count=word(ring+1136);
    if(count>64 || end<begin || (uint64_t(count)+1)*8!=end-begin || !readable(begin,end-begin))return;
    for(uint32_t at=begin;at<end;at+=8) {
        const uint32_t button=word(at);
        // 823F5F40 builds Kinect Guide as source 1, visual 9, action 7.
        if(!readable(button,320) || word(button+8)!=ring || word(button+308)!=1 ||
           word(button+272)!=9 || word(button+304)!=7)continue;
        // The same block then builds Change Kinect ID (visual 11) and Kinect Tuner (visual 7), source 1, action 7.
        // Shift those two visuals forward and make the third slot Photo Mode, so the order reads
        // Change Kinect ID / Kinect Tuner / Photo Mode / Cancel. Objects, count and geometry are unchanged.
        const auto system_button=[&](uint32_t slot,uint32_t visual) {
            if(slot>=end)return 0u;
            const uint32_t b=word(slot);
            return readable(b,320) && word(b+8)==ring && word(b+308)==1 && word(b+272)==visual &&
                word(b+304)==7 && word(b+300)==0 ? b : 0u;
        };
        uint32_t photo=button;
        if(const uint32_t id=system_button(at+8,11),tuner=system_button(at+16,7); id && tuner) {
            core::store(button+272,11,4);
            core::store(id+272,7,4);
            photo=tuner;
        }
        if(icon_visual()==UINT32_MAX)load_icon(ctx,base,race_root(),50000);
        const uint32_t visual=icon_visual();
        if(!install_label(ctx,base))unavailable("pause_font",race_root(),50000);
        core::store(photo+272,visual,4);
        core::store(photo+308,0,4);
        core::store(photo+304,action,4);
        core::store(photo+300,0,4);
        const uint32_t root=race_root(), list=readable(root,204)?word(root+200):0;
        const uint32_t array=readable(list,8)?word(list):0, count=readable(list,8)?word(list+4):0;
        std::lock_guard lock(icon_mutex);
        if(logged_pool.root!=root || logged_pool.list!=list || logged_pool.array!=array) {
            logged_pool={root,list,array,visual};
            core::diagnostic_log("LIVE photo_ring ready visual=%u count=%u\n",visual,count);
        }
        return;
    }
}
PPC_FUNC(sub_823F2880) {
    const uint32_t button=ctx.r3.u32;
    if(readable(button,320) && word(button+304)==action && word(button+308)==0 &&
       (word(button+272)==UINT32_MAX || word(button+272)!=icon_visual()))return;
    core_original_sub_823F2880(ctx,base);
}
PPC_FUNC(sub_823F2318) {
    const uint32_t button=ctx.r3.u32;
    if(!readable(button,320) || word(button+304)!=action || word(button+308)!=0 ||
       (word(button+272)!=UINT32_MAX && word(button+272)==icon_visual())) {
        core_original_sub_823F2318(ctx,base); return;
    }
    // Source >1 skips binding; keep the animation/hand updates and suppress only the final quad.
    const bool saved=blank_enlarged;
    blank_enlarged=true; core::store(button+308,2,4);
    try { core_original_sub_823F2318(ctx,base); }
    catch(...) { core::store(button+308,0,4); blank_enlarged=saved; throw; }
    core::store(button+308,0,4); blank_enlarged=saved;
}
PPC_FUNC(sub_8223CE58) {
    if(!blank_enlarged || ctx.lr!=0x823F2860)core_original_sub_8223CE58(ctx,base);
}
PPC_FUNC(sub_823F55D0) {
    const uint32_t ring=ctx.r3.u32, button=ctx.r4.u32;
    if(!pause_for(ctx,base,ring) || !button || button!=photo_button(ring)) {
        core_original_sub_823F55D0(ctx,base); return;
    }
    // Borrow the one-line label construction path, then use our own string; no existing record is changed.
    const uint32_t visual=word(button+272);
    core::store(button+272,14,4);
    try { core_original_sub_823F55D0(ctx,base); }
    catch(...) { core::store(button+272,visual,4); throw; }
    core::store(button+272,visual,4);
    const uint32_t text=word(ring+1156);
    if(readable(text,48)) { core::store(text+32,install_label(ctx,base)?label:39,4); core::store(text+40,1,1); }
}
PPC_FUNC(sub_823F4AF8) {
    const uint32_t ring=ctx.r3.u32, button=ctx.r5.u32;
    const uint32_t pause=pause_owner(ring);
    if(pause && button && button==photo_button(ring)) { request(ctx,base,pause,ring); return; }
    core_original_sub_823F4AF8(ctx,base);
}
PPC_FUNC(sub_82272358) {
    const uint32_t pause=ctx.r3.u32, ring=readable(pause,128)?word(pause+124):0;
    const bool owned=pause && pause_owner(ring)==pause;
    const bool confirm=owned && word(pause+104)==action && core::load(pause+120,1) && !core::load(pause+121,1);
    if(confirm)core::store(pause+120,0,1);
    core_original_sub_82272358(ctx,base);
    // vtable+56 can set selection/confirm here; consume our ID even if a rebuild already removed its button.
    if(owned && (word(pause+108)==action || (confirm && word(pause+108)==8))) {
        request(ctx,base,pause,ring); ctx.r3.u64=0;
    }
    // U3 replay loop: a playback (C+2142, set by sub_82249E50) that reaches the results ring (C+8 >= 14) starts again,
    // as if Replay (action 2, dispatched by sub_8224A500 from P+108) were chosen. Leaving stays on the playback's
    // own pause ring. Replays are local, so online races never get here (playback needs race kind 0).
    const uint32_t race=readable(0x83E52F8C,4)?word(0x83E52F8C):0;
    const uint32_t controller=readable(race,84)?word(race+80):0;
    if(owned && readable(controller,2144) && core::load(controller+2142,1) && word(controller+8)>=14 &&
       word(pause+108)==0 && !core::load(pause+120,1)) {
        core::store(pause+108,2,4);
        core::diagnostic_log("LIVE replay_loop restart phase=%u\n",word(controller+8));
    }
}
