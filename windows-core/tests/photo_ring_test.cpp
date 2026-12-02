// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime.h"
#include "photo_ring.h"
#include "photo_mode.h"
#include <array>
#include <fstream>
#include <iostream>
#include <set>
#include <cstdarg>
#define CHECK(x) do { if(!(x))throw std::runtime_error(#x); } while(0)

PPC_FUNC(sub_82405B08);
PPC_FUNC(sub_823F5880);
PPC_FUNC(sub_823F55D0);
PPC_FUNC(sub_823F4AF8);
PPC_FUNC(sub_82272358);
PPC_FUNC(sub_823F2880);
PPC_FUNC(sub_823F2318);
PPC_FUNC(sub_8223CE58);
using namespace core::photo_ring;
constexpr uint32_t race=0x100000, controller=0x101000, pause=0x102000, ring=0x103000, views=0x104000;
constexpr uint32_t root=0x105000, list=0x106000, entries=0x107000, resource=0x108000;
constexpr uint32_t manager=0x109000, banks=0x10A000, bank=0x10B000, font=0x10C000, table=0x10D000, glyphs=0x10E000;
constexpr uint32_t controller_table=0x10F000, texture_table=0x110000, text_object=0x111000;
static uint32_t heap=0x200000;
static uint32_t pool_count=21, visual=21, original_array=0, reuse_array=0, redirected_count=0;
enum class PoolFault { none, count, cookie, texture, allocation, missing };
static PoolFault pool_fault=PoolFault::none;
static unsigned actions=0, requests=0, textures=0, destroys=0, draws=0, updates=0;
static std::array<uint32_t,3> activated{};
static std::atomic<unsigned> loads=0;
static std::promise<void> preload_release;
static auto preload_gate=preload_release.get_future().share();
static bool result_screen=false, texture_failure=false, voice_confirm=false, label_throws=false, draw_throws=false;
static bool allocation_failure=false, select_in_controller=false, rebuild=true;
static std::array<uint32_t,6> normal;
static std::array<uint32_t,6*80> original_buttons;
static std::array<uint32_t,1184/4> original_ring;
static std::set<uint32_t> freed;
static std::vector<std::string> diagnostics;
static uint32_t word(uint32_t at) {return uint32_t(core::load(at,4));}
static void put(uint32_t at,uint32_t value) {core::store(at,value,4);}
static uint32_t allocate(uint32_t bytes) {
    if(allocation_failure)return 0;
    const uint32_t value=heap; heap+=(bytes+4095)&~4095u;
    guest_thread->memory->commit(value,bytes); return value;
}
namespace core {
void diagnostic_log(const char* format,...) {
    std::array<char,1024> text{};
    va_list args;va_start(args,format);vsnprintf(text.data(),text.size(),format,args);va_end(args);
    diagnostics.emplace_back(text.data());fputs(text.data(),stderr);
}
uint64_t load(uint32_t address,unsigned width) {
    uint8_t bytes[8]{}; guest_thread->memory->read(address,bytes,width);
    uint64_t value=0; for(unsigned i=0;i<width;++i)value=(value<<8)|bytes[i]; return value;
}
void store(uint32_t address,uint64_t value,unsigned width) {
    uint8_t bytes[8]{}; for(unsigned i=0;i<width;++i)bytes[i]=uint8_t(value>>((width-1-i)*8));
    guest_thread->memory->write(address,bytes,width);
}
void photo_mode_request_enter() {++requests; CHECK(word(pause+108)==8); CHECK(!load(pause+120,1));}
void call_indirect(PPCContext& ctx,uint8_t*,uint32_t address) {
    if(address==1) {CHECK(ctx.r3.u32==controller);ctx.r3.u64=result_screen;return;}
    CHECK(address==2); CHECK(ctx.r5.u32==65664 && ctx.r6.u32==0);
    CHECK(word(ctx.r4.u32)==0x44445320);
    ++textures; put(ctx.r3.u32+36,texture_failure?0:0x12345678); ctx.r4.u64=0xBAD;
}
std::vector<uint8_t> photo_ring::load_icon_asset(const std::filesystem::path& path,std::string_view name) {
    CHECK(!guest_thread && name==icon_name);
    ++loads;
    if(path=="missing")throw std::runtime_error("missing a00");
    preload_gate.wait();
    std::vector<uint8_t> bytes(65664); bytes[0]='D';bytes[1]='D';bytes[2]='S';bytes[3]=' ';return bytes;
}
}
PPC_FUNC(core_original_sub_823F2880) {++draws;CHECK(word(ctx.r3.u32+272)<word(list+4));}
PPC_FUNC(core_original_sub_8223CE58) {++draws;}
PPC_FUNC(core_original_sub_823F2318) {
    ++updates;
    if(word(ctx.r3.u32+308)==0)CHECK(word(ctx.r3.u32+272)<word(list+4));
    if(draw_throws)throw std::runtime_error("draw failure");
    ctx.lr=0x823F2860; sub_8223CE58(ctx,base);
}
PPC_FUNC(sub_82497D68) {ctx.r3.u64=allocate(ctx.r3.u32);}
PPC_FUNC(sub_82497DF8) {CHECK(freed.insert(ctx.r3.u32).second);}
PPC_FUNC(sub_823EE558) {put(ctx.r3.u32,texture_table); put(ctx.r3.u32+36,0);}
PPC_FUNC(sub_824A7858) {++destroys;put(ctx.r3.u32+36,0);}
PPC_FUNC(core_original_sub_82405B08) {
    const uint32_t id=word(ctx.r4.u32);
    if(id==50000 || id==50001) {
        const uint32_t count=id==50000?pool_count:7, target=id==50000?list:list+16;
        const uint32_t array=reuse_array?reuse_array:allocate(4+count*40); CHECK(array);
        if(reuse_array) { CHECK(freed.erase(array)==1); reuse_array=0; }
        put(array,count);put(target,array+4);put(target+4,count);put(ctx.r3.u32+(id==50000?200:204),target);
        for(uint32_t i=0;i<count;++i) {
            for(uint32_t j=0;j<40;j+=4)put(array+4+i*40+j,0x10000+i*40+j);
            put(array+4+i*40,texture_table);put(array+4+i*40+36,redirected_count && i>=redirected_count?0:100+i);
        }
        if(id==50000) {
            original_array=array;visual=count;
            if(pool_fault==PoolFault::count)put(list+4,65536);
            if(pool_fault==PoolFault::cookie)put(array,count+1);
            if(pool_fault==PoolFault::texture)put(array+4+(count-1)*40+36,0);
            if(pool_fault==PoolFault::allocation)allocation_failure=true;
            if(pool_fault==PoolFault::missing)put(ctx.r3.u32+200,0);
        }
    }
    if(redirected_count)put(word(0x83E52F94)+16,1);
    ctx.r3.u64=0xAA; ctx.r4.u64=0xBB;
}
PPC_FUNC(core_original_sub_823F3D18) {} // ring button add (U1 hook); the rebuild stub above lays the buttons out itself
PPC_FUNC(core_original_sub_823F5880) {
    if(rebuild) {
        // Five rotating entries (including a visual-9 lookalike), then 823F3EE8's uncounted fixed arrow.
        constexpr uint32_t visuals[]={9,11,9,17,7,6}, sources[]={0,1,1,0,1,1}, actions[]={5,7,7,2,7,8};
        guest_thread->memory->commit(heap,4096);
        for(uint32_t i=0;i<normal.size();++i) {
            const uint32_t button=normal[i]=heap+i*320;
            for(uint32_t j=0;j<320;j+=4)put(button+j,0x10000+i*320+j);
            put(button,i);put(button+4,0);put(button+8,ring);put(button+272,visuals[i]);put(button+276,0);
            put(button+280,0);put(button+292,UINT32_MAX);put(button+296,UINT32_MAX);
            put(button+300,0);put(button+304,actions[i]);put(button+308,sources[i]);
            if(i==5) {put(button,UINT32_MAX);put(button+276,1);}
            put(entries+i*8,button);put(entries+i*8+4,0x100+i);
            for(uint32_t j=0;j<80;++j)original_buttons[i*80+j]=word(button+j*4);
        }
        heap+=4096;
        put(ring+64,0);put(ring+68,0);put(ring+832,entries);put(ring+836,entries+48);put(ring+840,entries+64*8);
        put(ring+1136,5);put(ring+1112,std::bit_cast<uint32_t>(72.0f));
        for(uint32_t i=0;i<original_ring.size();++i)original_ring[i]=word(ring+i*4);
    }
    ctx.r3.u64=0xCC;ctx.r4.u64=0xDD;
}
static void check_ring(bool converted,bool blank=false) {
    for(uint32_t i=0;i<original_ring.size();++i)CHECK(word(ring+i*4)==original_ring[i]);
    for(uint32_t i=0;i<normal.size();++i) {
        CHECK(word(entries+i*8)==normal[i] && word(entries+i*8+4)==0x100+i);
        for(uint32_t j=0;j<80;++j) {
            if(converted && i==2 && (j*4==272 || j*4==300 || j*4==304 || j*4==308))continue;
            CHECK(word(normal[i]+j*4)==original_buttons[i*80+j]);
        }
    }
    if(converted)CHECK(word(normal[2]+272)==(blank?UINT32_MAX:visual) && word(normal[2]+308)==0 &&
                       word(normal[2]+304)==action && word(normal[2]+300)==0);
}
PPC_FUNC(core_original_sub_823F55D0) {
    const uint32_t selected=word(ctx.r4.u32+272);
    if(word(ctx.r4.u32+304)==action)CHECK(selected==14 && word(ctx.r4.u32+308)==0);
    if(label_throws)throw std::runtime_error("label failure");
    put(text_object+32,selected==17?9:13);put(text_object+44,3);put(ring+1156,text_object);
}
PPC_FUNC(core_original_sub_823F4AF8) {++actions;activated={ctx.r3.u32,ctx.r4.u32,ctx.r5.u32};}
PPC_FUNC(core_original_sub_82272358) {
    CHECK(ctx.r3.u32==pause);
    if(select_in_controller)put(pause+104,action);
    if(voice_confirm)core::store(pause+120,1,1);
    if(core::load(pause+121,1)) {core::store(pause+121,0,1);put(pause+108,0);ctx.r3.u64=1;}
    else if(core::load(pause+120,1)) {core::store(pause+120,0,1);put(pause+108,word(pause+104));ctx.r3.u64=1;}
    else ctx.r3.u64=0;
}
static void font_reset() {
    put(table+8,39);const uint32_t strings=allocate(39*4);
    put(table+12,strings);put(table+16,strings+39*4);put(table+20,strings+39*4);
    for(uint32_t i=0;i<39;++i)put(strings+i*4,0x30000000+i*4);
    put(glyphs,0x464F4E54);put(glyphs+4,0x44415446);put(glyphs+16,10);
    for(uint32_t i=0;i<10;++i) {core::store(glyphs+68+i*16,uint8_t(label_text[i]),2);core::store(glyphs+70+i*16,i+1,2);}
}
static void ring_reset() {put(ring+832,entries);put(ring+836,entries);put(ring+840,entries+64*8);put(ring+1136,0);}
static void invoke(PPCContext& ctx,PPCFunc* fn,uint32_t a,uint32_t b=0,uint32_t c=0) {
    ctx.r3.u64=a;ctx.r4.u64=b;ctx.r5.u64=c;fn(ctx,guest_thread->memory->base());
}
static void parser_checks(const char* actual) {
    constexpr size_t bundle=0x256E50, count=474, offset=0x2000;
    std::vector<uint8_t> bytes(bundle+offset+65664);
    const auto be=[&](size_t at,uint32_t value,unsigned width) {for(unsigned i=0;i<width;++i)bytes[at+i]=uint8_t(value>>((width-i-1)*8));};
    const auto le=[&](size_t at,uint32_t value) {for(unsigned i=0;i<4;++i)bytes[at+i]=uint8_t(value>>(i*8));};
    be(0,0x7061636B,4);be(bundle,count,2);be(bundle+2,1,2);be(bundle+4,offset,4);
    be(bundle+4+85*4,offset,4);be(bundle+4+count*4+85*4,65664,4);
    const size_t name=bundle+4+count*9+85;
    std::copy(icon_name.begin(),icon_name.end(),bytes.begin()+name);
    le(bundle+offset,0x20534444);le(bundle+offset+4,124);le(bundle+offset+12,256);le(bundle+offset+16,256);
    le(bundle+offset+8,0x81007);le(bundle+offset+20,65536);le(bundle+offset+76,32);le(bundle+offset+80,4);
    le(bundle+offset+84,0x35545844);le(bundle+offset+108,0x1000);
    CHECK(icon_dds(bytes).size()==65664);
    const std::string alternate="icon\\icon_op_otherx";
    CHECK(alternate.size()==icon_name.size());
    std::copy(alternate.begin(),alternate.end(),bytes.begin()+name);
    CHECK(icon_dds(bytes,alternate).size()==65664);
    std::copy(icon_name.begin(),icon_name.end(),bytes.begin()+name);
    const auto rejects=[&] {try {icon_dds(bytes);}catch(const std::exception&){return true;}return false;};
    bytes[name]='x';CHECK(rejects());bytes[name]='i';
    be(bundle+4+85*4,0xFFFFFFFF,4);CHECK(rejects());be(bundle+4+85*4,offset,4);
    bytes.pop_back();CHECK(rejects());
    for(size_t size: {0u,8u,0x256E50u}) {bool bad=false;try {icon_dds(std::span(bytes).first(size));}catch(const std::exception&){bad=true;}CHECK(bad);}
    if(actual) {
        std::ifstream input(actual,std::ios::binary|std::ios::ate);CHECK(input);
        std::vector<uint8_t> local(size_t(input.tellg()));input.seekg(0);input.read(reinterpret_cast<char*>(local.data()),local.size());
        CHECK(input && icon_dds(local).size()==65664);
        CHECK(icon_dds(local,"icon\\icon_mydata").size()==65664);
    }
}
int main(int argc,char** argv) {
    try {
        parser_checks(argc>1?argv[1]:nullptr);
        {
            IconAsset missing;missing.start("missing",icon_name);
            for(unsigned i=0;i<2;++i) {
                bool failed=false;
                try {missing.bytes();}catch(const std::exception&){failed=true;}
                CHECK(failed);missing.start("missing",icon_name);
            }
        }
        CHECK(loads==1);
        GuestMemory memory;GuestThreadState state;state.memory=&memory;guest_thread=&state;
        memory.commit(0x100000,0x12000);memory.commit(0x83E50000,0x10000);
        put(0x83E52F8C,race);put(race+80,controller);put(controller,controller_table);put(controller_table+52,1);
        put(controller+2088,pause);put(pause,0x8219FB3C);put(pause+124,ring);core::store(pause+123,1,1);put(pause+108,8);
        put(0x83E52F5C,views);put(views+152,1);put(views+156,1);put(0x83E52FA0,root);put(resource,50000);
        put(texture_table+4,2);put(0x83E52EF8,manager);put(manager+4,banks);put(banks+12,bank);put(bank+4,font);
        put(font+16,table);put(font+8,glyphs);font_reset();ring_reset();PPCContext ctx{};
        // No preload and a pending preload both convert Guide, with no texture index dereference.
        pool_count=22;invoke(ctx,core_original_sub_82405B08,root,resource);
        invoke(ctx,sub_823F5880,ring,race);check_ring(true,true);CHECK(!textures && word(list+4)==22);
        const auto blank_messages=diagnostics.size();
        invoke(ctx,sub_823F5880,ring,race);check_ring(true,true);CHECK(diagnostics.size()==blank_messages);
        invoke(ctx,sub_823F2880,normal[2]);invoke(ctx,sub_823F2318,normal[2]);CHECK(!draws && updates==1);
        CHECK(word(normal[2]+308)==0);
        draw_throws=true;bool draw_failed=false;
        try {invoke(ctx,sub_823F2318,normal[2]);}catch(const std::exception&){draw_failed=true;}
        CHECK(draw_failed && word(normal[2]+308)==0);draw_throws=false;
        invoke(ctx,sub_8223CE58,0);CHECK(draws==1);
        invoke(ctx,sub_823F55D0,ring,normal[2]);CHECK(word(text_object+32)==label);
        invoke(ctx,sub_823F4AF8,ring,0,normal[2]);CHECK(requests==1 && !actions);requests=0;
        icon_asset.start("a00",icon_name);
        const auto wait_start=std::chrono::steady_clock::now();
        invoke(ctx,sub_823F5880,ring,race);check_ring(true,true);
        CHECK(std::chrono::steady_clock::now()-wait_start<std::chrono::seconds(1));
        CHECK(!textures && word(list+4)==22);
        preload_release.set_value();
        CHECK(icon_asset.bytes().size()==65664);CHECK(loads==2);
        icon_asset.start("missing",icon_name);CHECK(loads==2);
        // Byte readiness never changes an already built blank button; a rebuild picks it up.
        rebuild=false;invoke(ctx,sub_823F5880,ring,race);check_ring(true,true);CHECK(!textures);rebuild=true;
        invoke(ctx,sub_823F5880,ring,race);check_ring(true);CHECK(textures==1 && word(list+4)==23);
        CHECK(std::count_if(diagnostics.begin(),diagnostics.end(),[](const auto& s){return s.starts_with("LIVE photo_ring ready");})==1);
        for(uint32_t id: {50001u,50004u,50010u,12345u}) {
            put(resource,id);invoke(ctx,sub_82405B08,root,resource);
            CHECK(loads==2 && textures==1 && word(list+4)==23);
        }
        put(resource,50000);pool_count=21;
        texture_failure=true;invoke(ctx,sub_82405B08,root,resource);CHECK(word(list+4)==21 && textures==1);
        CHECK(ctx.r3.u32==0xAA && ctx.r4.u32==0xBB);
        invoke(ctx,sub_823F5880,ring,race);check_ring(true,true);CHECK(word(list+4)==21 && destroys==1);
        texture_failure=false;invoke(ctx,sub_823F5880,ring,race);check_ring(true);CHECK(word(list+4)==22 && word(word(list)-4)==22);
        for(uint32_t i=0;i<21;++i)CHECK(word(word(list)+i*40+36)==100+i);
        for(auto fault: {PoolFault::count,PoolFault::cookie,PoolFault::texture,PoolFault::allocation,PoolFault::missing}) {
            pool_fault=fault;const auto before_loads=loads.load();
            for(unsigned repeat=0;repeat<2;++repeat) {
                invoke(ctx,sub_82405B08,root,resource);
                CHECK(!freed.contains(original_array));
                invoke(ctx,sub_823F5880,ring,race);check_ring(true,true);allocation_failure=false;
            }
            CHECK(loads==before_loads);
        }
        pool_fault=PoolFault::none;
        pool_count=0;const auto before_loads=loads.load();
        invoke(ctx,sub_82405B08,root,resource);invoke(ctx,sub_823F5880,ring,race);
        check_ring(true,true);CHECK(loads==before_loads);
        // Recreate the same list address, including a native count equal to our previous extended count.
        for(uint32_t count: {21u,22u,37u}) {
            pool_count=count;const auto before_loads=loads.load(), before_textures=textures;
            invoke(ctx,sub_82405B08,root,resource);
            CHECK(word(list+4)==count && textures==before_textures);
            invoke(ctx,sub_823F5880,ring,race);
            CHECK(word(list+4)==count+1 && word(word(list)-4)==count+1 && freed.contains(original_array));
            CHECK(loads==before_loads && textures==before_textures+1);
            for(uint32_t i=0;i<count*40;i+=4)CHECK(word(word(list)+i)==word(original_array+4+i));
            CHECK(word(word(list)+count*40+36)==0x12345678);
            const auto messages=diagnostics.size();
            for(uint32_t id: {50001u,50004u,50010u}) {put(resource,id);invoke(ctx,sub_82405B08,root,resource);}
            CHECK(diagnostics.size()==messages && loads==before_loads && textures==before_textures+1);
            CHECK(word(list+4)==count+1 && word(root+204)==list+16 && word(list+20)==7);
            put(resource,50000);
        }
        CHECK(diagnostics.back()=="LIVE photo_ring ready visual=37 count=38\n");
        const auto loaded=loads.load(), created=textures;
        const std::array<std::pair<uint32_t,uint32_t>,8> blocked={{{0x83E52F8C,0},{controller+2088,0},{pause+124,ring+4},
            {pause,0},{views+152,2},{views+156,2},{ring+1144,1},{ring+1144,2}}};
        for(auto [at,value]:blocked) {const auto old=word(at);put(at,value);invoke(ctx,sub_823F5880,ring,race);check_ring(false);put(at,old);}
        core::store(pause+123,0,1);invoke(ctx,sub_823F5880,ring,race);check_ring(false);core::store(pause+123,1,1);
        result_screen=true;invoke(ctx,sub_823F5880,ring,race);check_ring(false);result_screen=false;
        invoke(ctx,sub_823F5880,ring,race+4);check_ring(false);
        font_reset();
        put(0x83E52EF8,0);invoke(ctx,sub_823F5880,ring,race);check_ring(true);
        invoke(ctx,sub_823F55D0,ring,normal[2]);CHECK(word(text_object+32)==39);put(0x83E52EF8,manager);
        allocation_failure=true;invoke(ctx,sub_823F5880,ring,race);check_ring(true);CHECK(word(table+8)==39);allocation_failure=false;
        core::store(glyphs+68,'X',2);invoke(ctx,sub_823F5880,ring,race);check_ring(true);CHECK(word(table+8)==39);core::store(glyphs+68,'P',2);
        const uint32_t old_strings=word(table+12);
        invoke(ctx,sub_823F5880,ring,race);check_ring(true);CHECK(word(table+8)==41);
        CHECK(ctx.r3.u32==0xCC && ctx.r4.u32==0xDD && freed.contains(old_strings));
        for(uint32_t i=0;i<39;++i)CHECK(word(word(table+12)+i*4)==0x30000000+i*4);
        const uint32_t tokens=word(word(table+12)+40*4);CHECK(word(tokens+40)==0x01000000);
        for(uint32_t i=0;i<10;++i)CHECK(core::load(glyphs+68+(word(tokens+i*4)-1)*16,2)==uint8_t(label_text[i]));
        invoke(ctx,sub_823F5880,ring,race);check_ring(true);CHECK(loads==loaded && textures==created);
        for(uint32_t family=0;family<2;++family)for(uint32_t mode=0;mode<6;++mode)for(uint32_t kind=0;kind<7;++kind) {
            ring_reset();put(race+160,family);put(race+156,mode);put(controller+12,kind);
            invoke(ctx,sub_823F5880,ring,race);check_ring(true);
            const uint32_t previous=normal[2];invoke(ctx,sub_823F5880,ring,race);check_ring(true);
            CHECK(normal[2]!=previous);
        }
        // Reapplying the post-build conversion leaves the same button and its live hand attachment intact.
        rebuild=false;const uint32_t button=normal[2];
        invoke(ctx,sub_823F5880,ring,race);check_ring(true);
        put(ring+64,button);put(button+280,123);
        invoke(ctx,sub_823F5880,ring,race);CHECK(word(ring+64)==button && word(button+280)==123);
        put(button+272,9);put(button+308,1);put(button+304,7);put(button+300,55);
        invoke(ctx,sub_823F5880,ring,race);
        CHECK(word(button+272)==visual && word(button+308)==0 && word(button+304)==action && !word(button+300));
        CHECK(word(ring+64)==button && word(button+280)==123);
        put(ring+64,0);put(button+280,0);
        // Missing Guide, lookalikes, and invalid vectors must not trigger a replacement or an insertion.
        for(auto [at,value]:std::array<std::pair<uint32_t,uint32_t>,8>{{{button+8,ring+4},{button+308,0},{button+272,11},
            {button+304,5},{ring+1136,65},{ring+836,entries-8},{ring+836,entries+40},{ring+832,0}}}) {
            put(button+272,9);put(button+308,1);put(button+304,7);
            const uint32_t old=word(at);put(at,value);invoke(ctx,sub_823F5880,ring,race);
            CHECK(word(button+304)==(at==button+304?value:7));put(at,old);
        }
        put(entries+16,0);invoke(ctx,sub_823F5880,ring,race);CHECK(word(button+304)==7);put(entries+16,button);
        invoke(ctx,sub_823F5880,ring,race);check_ring(true);
        invoke(ctx,sub_823F55D0,ring,button);CHECK(word(text_object+32)==40 && word(text_object+44)==3 && word(button+272)==visual);
        label_throws=true;bool threw=false;try {invoke(ctx,sub_823F55D0,ring,button);}catch(const std::exception&){threw=true;}
        CHECK(threw && word(button+272)==visual);label_throws=false;
        put(button+304,2);put(button+272,17);invoke(ctx,sub_823F55D0,ring,button);CHECK(word(text_object+32)==9);
        invoke(ctx,sub_823F4AF8,ring,0,button);CHECK(actions==1);put(button+304,action);put(button+272,visual);
        put(ring+64,button);put(button+280,123);put(ring+68,normal[1]);put(normal[1]+280,456);core::store(pause+120,1,1);
        invoke(ctx,sub_823F4AF8,ring,0,button);
        CHECK(requests==1 && actions==1 && !word(ring+64) && !word(button+280) && !word(ring+68) && !word(normal[1]+280));
        put(pause+104,action);invoke(ctx,sub_82272358,pause);CHECK(requests==1 && ctx.r3.u32==0);
        core::store(pause+120,1,1);invoke(ctx,sub_82272358,pause);CHECK(requests==2 && ctx.r3.u32==0 && word(pause+108)==8);
        voice_confirm=true;invoke(ctx,sub_82272358,pause);CHECK(requests==3 && ctx.r3.u32==0 && word(pause+108)==8);voice_confirm=false;
        put(pause+104,0);voice_confirm=true;select_in_controller=true;invoke(ctx,sub_82272358,pause);
        CHECK(requests==4 && ctx.r3.u32==0 && word(pause+108)==8);voice_confirm=false;select_in_controller=false;
        put(views+156,2);invoke(ctx,sub_823F4AF8,ring,0,button);CHECK(requests==4 && actions==1 && word(pause+108)==8);
        core::store(pause+120,1,1);invoke(ctx,sub_82272358,pause);CHECK(requests==4 && ctx.r3.u32==0 && word(pause+108)==8);
        voice_confirm=true;invoke(ctx,sub_82272358,pause);CHECK(requests==4 && ctx.r3.u32==0 && word(pause+108)==8);voice_confirm=false;
        put(views+156,1);
        ring_reset();voice_confirm=true;invoke(ctx,sub_82272358,pause);
        CHECK(requests==4 && ctx.r3.u32==0 && word(pause+108)==8);voice_confirm=false;
        put(ring+1136,5);put(ring+836,entries+48);
        core::store(pause+120,1,1);core::store(pause+121,1,1);invoke(ctx,sub_82272358,pause);
        CHECK(requests==4 && ctx.r3.u32==1 && word(pause+108)==0);
        put(pause+104,1);put(pause+108,8);invoke(ctx,sub_82272358,pause);CHECK(word(pause+108)==1 && requests==4);
        CHECK(word(controller+2088)==pause && word(pause+124)==ring && core::load(pause+123,1)==1);
        CHECK(loads==loaded && textures==created);
        // Reuse both guest addresses: a failed reload must not mistake the old appended slot for our icon.
        rebuild=true;ring_reset();pool_count=21;invoke(ctx,sub_82405B08,root,resource);invoke(ctx,sub_823F5880,ring,race);
        reuse_array=word(list)-4;CHECK(freed.insert(reuse_array).second);
        pool_count=22;texture_failure=true;
        invoke(ctx,sub_82405B08,root,resource);invoke(ctx,sub_823F5880,ring,race);
        check_ring(true,true);CHECK(word(list+4)==22 && !freed.contains(original_array));
        texture_failure=false;
        invoke(ctx,sub_823F5880,ring,race);invoke(ctx,sub_823F5880,ring,race);
        check_ring(true);CHECK(word(list+4)==23 && word(normal[2]+272)==22);
        // sau's zero offset allocates 0x7061 wrappers, while sau_ST loads only 21; its loader then goes away.
        const uint32_t loader=allocate(4096), data=allocate(4096);
        put(0x83E52F94,loader);put(loader+4,data);put(loader+8,data+8);put(loader+16,0);
        put(data,0x70615354);put(data+4,1);put(data+8,32);core::store(data+32,21,2);core::store(data+34,1,2);
        redirected_count=21;pool_count=0x7061;
        invoke(ctx,sub_82405B08,root,resource);CHECK(word(list+4)==0x7061);
        put(0x83E52F94,0);put(data,0);redirected_count=0;
        invoke(ctx,sub_823F5880,ring,race);check_ring(true);
        CHECK(word(list+4)==0x7062 && word(word(list)-4)==0x7062 && word(normal[2]+272)==0x7061);
        for(uint32_t i=0;i<pool_count*40;i+=4)CHECK(word(word(list)+i)==word(original_array+4+i));
        CHECK(diagnostics.back()=="LIVE photo_ring ready visual=28769 count=28770\n");
        invoke(ctx,sub_823F2880,normal[2]);invoke(ctx,sub_823F2318,normal[2]);CHECK(draws==3);
        for(unsigned fault=0;fault<4;++fault) {
            put(data,0x70615354);put(loader+16,fault==0?1:0);put(0x83E52F94,loader);
            redirected_count=21;invoke(ctx,sub_82405B08,root,resource);redirected_count=0;put(0x83E52F94,0);
            if(fault==1)put(word(list)+20*40+36,0);
            if(fault==2)put(word(list)+21*40+36,1);
            if(fault==3)put(list+4,20);
            invoke(ctx,sub_823F5880,ring,race);check_ring(true,true);
            const auto before_draws=draws;
            invoke(ctx,sub_823F2880,normal[2]);invoke(ctx,sub_823F2318,normal[2]);CHECK(draws==before_draws);
        }
        // Activation still consumes our ID if a texture pool disappears before the next build.
        put(normal[2]+272,28769);put(0x83E52FA0,0);
        const auto before_requests=requests, before_actions=actions, before_draws=draws;
        invoke(ctx,sub_823F2880,normal[2]);invoke(ctx,sub_823F2318,normal[2]);CHECK(draws==before_draws);
        invoke(ctx,sub_823F4AF8,ring,0,normal[2]);CHECK(requests==before_requests+1 && actions==before_actions);
        put(0x83E52FA0,root);
        CHECK(loads==loaded);
        for(const auto& message:diagnostics)if(message.find("unavailable")!=std::string::npos)
            CHECK(std::count(diagnostics.begin(),diagnostics.end(),message)==1);
        put(pause+20,3);put(pause+120,0);put(ring+1140,1);put(ring+1144,0);put(ring+100,1);
        core::store(pause+123,1,1);put(0x83E52F7C,text_object);put(text_object+12,0);
        put(normal[4]+272,8);
        const auto start=[&](bool down,bool photo=false){return cancel_pause(ctx,memory.base(),down,photo);};
        CHECK(!start(true) && !start(true)); // Opening press, then held: never cancel.
        CHECK(!start(false));ctx.r3.u64=123;ctx.r4.u64=456;ctx.r5.u64=789;
        const auto before_cancel=actions;
        CHECK(start(true) && actions==before_cancel+1 && (activated==std::array<uint32_t,3>{ring,0,normal[4]}));
        CHECK(ctx.r3.u64==123 && ctx.r4.u64==456 && ctx.r5.u64==789 && !start(true));
        for(auto [at,value]:std::array<std::pair<uint32_t,uint32_t>,12>{{{pause+20,2},{pause+20,4},{pause,0},
            {ring+1140,0},{ring+1140,2},{ring+1144,1},{ring+100,0},{text_object+12,1},
            {ring+836,entries+40},{normal[4]+308,0},{normal[4]+304,8},{normal[4]+272,7}}}) {
            start(false);const auto old=word(at);put(at,value);CHECK(!start(true));put(at,old);
            CHECK(!start(true)); // An ignored edge is never queued through an animation/dialog.
        }
        start(false);CHECK(!start(true,true));CHECK(!start(true));
        start(false);result_screen=true;CHECK(!start(true));result_screen=false;
        start(false);CHECK(start(true));
        std::cout<<"Photo ring checks passed\n";
    }catch(const std::exception& e) {try {preload_release.set_value();}catch(...){}std::cerr<<e.what()<<'\n';return 1;}
}
