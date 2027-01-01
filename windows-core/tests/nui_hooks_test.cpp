// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime.h"
#include "local_profile.h"
#include "diagnostics.h"
#include "input_script.h"
#include "input_runtime.h"
#include "guest_services.h"
#include "race_observer.h"
#include "guest_device.h"
#include "photo_ring.h"
#include "logic_rate.h"
#include <Windows.h>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <io.h>
#include <thread>
#include <vector>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
static unsigned originals=0, callbacks=0;
bool core::photo_ring::cancel_pause(PPCContext&,uint8_t*,bool,bool) {return false;}
// No sensor in this test: the pads' emulated skeleton.
namespace core::kinect { struct StandIn; bool wanted(){return false;} bool active(){return false;} bool write_skeleton(uint32_t,bool,bool){return false;} bool take_pause(){return false;} bool tracking(){return false;} bool manual(){return false;} bool stand_in(StandIn&){return false;} bool sensor_id(uint32_t){return false;} bool hand_point(float&,float&){return false;} uint32_t identify(uint32_t,bool){return 0xFFFFFFFEu;} }
static bool callback_throws=false;
static unsigned sounds=0, expected_sound=0;
static std::shared_ptr<void> event;
static unsigned camera_originals=0, depth_originals=0;
static bool camera_opens=false;
static uint32_t preparation_next=~0u;
static unsigned preparation_originals=0, acceleration_originals=0, loading_originals=0;
static bool source_throws=false;
static bool menu_services=false;
static unsigned menu_service_calls=0;
#define STUB(name) PPC_FUNC(core_original_##name) { ++originals; }
STUB(sub_824B1588) STUB(sub_8276FD88) STUB(sub_8276DF30) STUB(sub_82770668)
STUB(sub_8276FEE0) STUB(sub_827707B0) STUB(sub_82764620) STUB(sub_82438930)
STUB(sub_82246818) STUB(sub_8224C8B0)
PPC_FUNC(core_original_sub_82249328) {++loading_originals;ctx.r3.u64=0x55;ctx.r4.u64=0x66;}
STUB(sub_8224E2E0)
STUB(sub_822724B0)
STUB(sub_822C8650)
STUB(sub_822C8778)
STUB(sub_822C9050)
STUB(sub_822C9180)
STUB(sub_822C9938)
STUB(sub_822C9BF0)
STUB(sub_822C9E90)
STUB(sub_822CA518)
STUB(sub_822CA6B0)
STUB(sub_822CA810)
STUB(sub_822CAC90)
STUB(sub_822CB0B8)
STUB(sub_822CB340)
STUB(sub_822CB840)
STUB(sub_822CB9B8)
STUB(sub_822CBD28)
STUB(sub_822CBF30)
STUB(sub_822CC2D0)
STUB(sub_822CC590)
STUB(sub_822CC8F0)
STUB(sub_822CCD98)
STUB(sub_822CD068)
STUB(sub_822CD3F0)
STUB(sub_822CD638)
STUB(sub_822CD960)
STUB(sub_822CDDB0)
STUB(sub_822A8AB0)
STUB(sub_822CDEE0)
STUB(sub_822CE118)
static std::vector<std::pair<uint32_t,uint32_t>> hud_calls;
PPC_FUNC(core_original_sub_823FAEC0) {}
static unsigned hands_originals=0;
PPC_FUNC(core_original_sub_822C8D88) { ++hands_originals; ctx.r3.u64=7; }
PPC_FUNC(core_original_sub_823DC2D0) { ctx.r3.u64=core::load(ctx.r3.u32+940,4); }
PPC_FUNC(core_original_sub_82408998) { hud_calls.push_back({ctx.r3.u32,ctx.r4.u32}); }
PPC_FUNC(core_original_sub_82456700) { ++menu_service_calls; }
PPC_FUNC(core_original_sub_824578F0) {
    if (menu_services) {
        const PPCContext saved=ctx;
        ctx.r3.u64-=36; ctx.r4.u64=0; sub_82456700(ctx,base);
        ctx=saved;
    }
    ctx.r3.u64=0x55;
}
PPC_FUNC(core_original_sub_82463808) { ctx.r3.u64=1; }
STUB(sub_8246A6D0)
STUB(sub_82764728)

PPC_FUNC(sub_82457348) { ctx.r3.u64=0; }
PPC_FUNC(sub_8245B130) { ctx.r3.u64=1; }
PPC_FUNC(sub_824603B8) {}
PPC_FUNC(sub_82460668) {}
PPC_FUNC(sub_82454848) {}
PPC_FUNC(sub_822C8958) {}
PPC_FUNC(core_original_sub_822B72E0) {
    ++preparation_originals;
    if (preparation_next!=~0u) core::store(ctx.r3.u32+2408,preparation_next,4);
    ctx.r3.u64=0x55;
}
PPC_FUNC(core_original_sub_822C9A80) { ++acceleration_originals; ctx.r3.u64=42; }
PPC_FUNC(core_original_sub_822CAF48) { ++acceleration_originals; ctx.r3.u64=43; }
PPC_FUNC(core_original_sub_82918418) { ctx.r3.u64=core::load(ctx.r3.u32+4,4); }
PPC_FUNC(core_original_sub_822C6200) {
    ctx.r3.u64=core::load(ctx.r3.u32,4);
    sub_82918418(ctx,base);
    if (source_throws) throw std::runtime_error("source failed");
}
PPC_FUNC(core_original_sub_82494658) { ++originals; core::zero(ctx.r3.u32+5440,12); }
PPC_FUNC(core_original_sub_823EF348) { ++originals; ctx.r3.u64=3; }
PPC_FUNC(core_original_sub_82437F38) {
    ++camera_originals;
    const uint32_t object=ctx.r3.u32;
    for (unsigned offset=12;offset<28;offset+=4) CHECK(core::load(object+offset,4)==0);
    if (camera_opens)
        for (unsigned offset=12;offset<28;offset+=4) core::store(object+offset,0x12340000+offset,4);
    core::store(object+77,camera_opens,1);
    ctx.r3.u64=0xABCD; ctx.r4.u64=0x5678;
}
PPC_FUNC(core_original_sub_82439530) { ++depth_originals; ctx.r3.u64=0x55; }
PPC_FUNC(core_original_sub_8244BCB8) {} // menu cursor drawer (orb)
PPC_FUNC(core_original_sub_82455EB8) {} // menu cursor update
PPC_FUNC(sub_8222FA18) {
    // ACH-PAUSE: 8222FA18(player, bank 16, cue 8 cancel / 1 confirm); expected_sound keeps the legacy 8/16 naming.
    CHECK(ctx.r3.u32==0x12345678 && ctx.r4.u32==16 && ctx.r5.u32==(expected_sound==8 ? 8u : 1u));
    ++sounds; ctx.r4.u64=99; ctx.r5.u64=99; ctx.lr=99;
}
namespace core {
std::shared_ptr<void> retain_native_event(uint32_t handle) { return handle==77 ? event : nullptr; }
}
static uint32_t identity_expected=1;
PPC_FUNC(identity_callback) {
    CHECK(ctx.r3.u32==123);
    CHECK(core::load(ctx.r4.u32,4)==1 && core::load(ctx.r4.u32+4,4)==identity_expected);
    CHECK(core::load(ctx.r4.u32+12,4)==(identity_expected==1 && core::profile_for(0) ? 0u : 0xFFFFFFFEu));
    ++callbacks; ctx.r5.u64=42;
    if (callback_throws) throw std::runtime_error("callback failed");
}
PPC_FUNC(menu_update) {}
PPCFuncMapping PPCFuncMappings[]={{0x82210000,identity_callback},{0x824578F0,menu_update},{0x8244F880,menu_update},{0,nullptr}};
static void check_game_patches(PPCContext& ctx,GuestMemory& memory) {
    constexpr uint32_t object=0x15000, manager=0x16000;
    const unsigned cameras_before=camera_originals, depths_before=depth_originals;
    for (bool opens : {false,true}) {
        camera_opens=opens;
        std::array<uint8_t,84> dirty; dirty.fill(0xA5);
        memory.write(object,dirty.data(),dirty.size());
        ctx.r3.u64=object;
        sub_82437F38(ctx,memory.base());
        CHECK(ctx.r3.u32==0xABCD && ctx.r4.u32==0x5678);
        CHECK(core::load(object+8,4)==0xA5A5A5A5 && core::load(object+28,4)==0xA5A5A5A5);
        for (unsigned offset=12;offset<28;offset+=4)
            CHECK(core::load(object+offset,4)==(opens ? 0x12340000+offset : 0));
        CHECK(core::load(object+77,1)==unsigned(opens));
    }
    CHECK(camera_originals==cameras_before+2);
    core::store(manager+7736,0,4);
    ctx.r3.u64=manager; ctx.r4.u64=0x8765; ctx.lr=0x1234;
    const auto watch=memory.watch(manager,7740);
    for (unsigned i=0;i<6;++i) sub_82439530(ctx,memory.base());
    CHECK(depth_originals==depths_before && !memory.written_since(watch));
    CHECK(ctx.r3.u32==manager && ctx.r4.u32==0x8765 && ctx.lr==0x1234);
    core::store(manager+7736,object,4);
    sub_82439530(ctx,memory.base());
    CHECK(depth_originals==depths_before+1 && ctx.r3.u32==0x55);
}
static void check_loadgate(PPCContext& ctx,GuestMemory& memory) {
    struct Backend : core::GraphicsBackend {
        core::live::PsoLoadGate gate;
        bool enabled=true;
        void create(uint32_t,uint32_t) override {}
        void present() override {}
        bool pso_loadgate_enabled() const override {return enabled;}
        void pso_loadgate_constructed(core::live::LoadGateGuest guest) override {gate.constructed(guest);}
        bool pso_loadgate(core::live::LoadGateGuest guest) override {return gate.poll(guest,9,0,1)==core::live::LoadGateResult::hold;}
    } backend;
    const auto saved=ctx;
    memory.commit(0x82B05000,0x1000);core::store(0x82B0569F,1,1);
    constexpr uint32_t race=0x24000,controller=0x25000,screen=0x26000,manager=0x27000;
    core::store(0x83E52F8C,race,4);core::store(race+80,controller,4);core::store(race+128,4,4);core::store(race+156,0,4);
    core::store(controller,0x8219EB78,4);core::store(controller+12,4,4);core::store(controller+140,0,4);
    core::store(controller+8,1,4);core::store(controller+2146,10,1);
    core::store(0x83E53154,screen,4);core::store(screen,0x82198C18,4);core::store(screen+108,0,1);
    core::store(0x83E52FDC,manager,4);core::store(manager+72,0,4);
    core::GuestDevice device(memory,backend);guest_thread->device=&device;
    backend.pso_loadgate_constructed({race,controller,4,true});backend.gate.phase(7);
    const auto watch=memory.watch(controller,2147);
    ctx.r3.u64=controller;ctx.r4.u64=0x1234;ctx.lr=0x5678;
    sub_82249328(ctx,memory.base());
    CHECK(ctx.r3.u64==0 && ctx.r4.u64==0x1234 && ctx.lr==0x5678 && !loading_originals);
    CHECK(!memory.written_since(watch) && !core::load(screen+108,1));
    backend.gate.snapshot={backend.gate.generation,7,{},true,true};
    ctx.r3.u64=controller;sub_82249328(ctx,memory.base());CHECK(loading_originals==1 && ctx.r3.u64==0x55 && ctx.r4.u64==0x66);
    ctx.r3.u64=controller;sub_82249328(ctx,memory.base());CHECK(loading_originals==2); // NUI handshake can reenter the original.
    // B1: the user's Time Attack contract (TA table, mode 1, variant n) registers through the real constructor hook
    // and holds at the final loading poll.
    core::store(controller+12,1,4);core::store(race+160,1,4);
    const auto originals_before=originals; // the constructor stub counts as an original; keep main()'s absolute counts
    ctx.r3.u64=race;sub_82246818(ctx,memory.base());originals=originals_before;
    CHECK(backend.gate.capable && backend.gate.owner.mode==1 && backend.gate.owner.variant==1 && !backend.gate.owner.legacy);
    ctx.r3.u64=controller;sub_82249328(ctx,memory.base());CHECK(ctx.r3.u64==0 && loading_originals==2);
    core::store(controller+12,4,4);core::store(race+160,0,4);
    backend.gate.constructed({race,controller,4,true});core::store(0x83E52F8C,1,4);
    ctx.r3.u64=controller;sub_82249328(ctx,memory.base());CHECK(loading_originals==3 && !backend.gate.capable);
    backend.enabled=false;ctx.r3.u64=controller;sub_82249328(ctx,memory.base());CHECK(loading_originals==4);
    guest_thread->device=nullptr;core::store(0x83E52F8C,0,4);core::store(0x83E53154,0,4);core::store(0x83E52FDC,0,4);
    // core::zero models dcbz (at most one 128-byte block); clear the fixture span with a plain write.
    const std::vector<uint8_t> cleared(manager+0x1000-race);memory.write(race,cleared.data(),cleared.size());
    core::store(0x82B0569F,0,1);ctx=saved;
}
static void check_scene_cursor(PPCContext& ctx,GuestMemory& memory,const std::filesystem::path& fixture) {
    _putenv_s("CORE_INPUT_SCRIPT",fixture.string().c_str()); core::initialize_input_script();
    core::input_script()->anchor(core::InputAnchor::menu_ready,0);
    core::store(0x83E52F8C,0,4);
    constexpr uint32_t manager=0x25000, page=0x27000, frame=0x10000;
    core::store(manager+80,0x26000,4); core::store(manager+84,0x26008,4);
    core::store(0x26000,page,4); core::store(page+344,6,4); core::store(page+320,0,4);
    const auto menu=[&] { ctx.r3.u64=manager+36; core::call_indirect(ctx,memory.base(),0x824578F0); };
    const auto advance=[&](unsigned count) {
        for (unsigned i=0;i<count;++i) { ctx.r3.u64=0x11000; sub_82494658(ctx,memory.base()); }
    };
    const auto hand=[&](float x,float y) {
        ctx.r4.u64=frame; sub_827707B0(ctx,memory.base());
        CHECK(core::load(frame+48+32+11*16,4)==std::bit_cast<uint32_t>(x));
        CHECK(core::load(frame+48+32+11*16+4,4)==std::bit_cast<uint32_t>(y));
        CHECK(core::load(frame+48+32+11*16+8,4)==std::bit_cast<uint32_t>(2.25f));
    };
    const auto sample=[&](uint64_t tick) { CHECK(core::input_script()->sample(tick).empty()); };
    menu(); sample(0); hand(-0.046f,0.526f);
    sample(1000); hand(-0.046f,0.526f); // Active P1 page owns START.
    sample(2000); hand(-0.046f,0.526f); advance(30);
    sample(3000); hand(-0.046f,0.526f); // Exactly 30 updates is still recent.
    advance(1); hand(-0.046f,0.526f); // Holding START never retries a blocked edge.
    sample(4000); hand(-0.046f,0.526f);
    sample(5000); hand(0.175f,0.2f);
    hand(0.175f,0.2f); // Holding keeps the hand on SKIP.
    sample(6000); hand(-0.046f,0.526f); // Release stops charging.
    core::store(0x12000+124,4,4); ctx.r3.u64=0x12000; ctx.r4.u64=0x13000;
    sub_823EF348(ctx,memory.base()); hand(-0.046f,0.526f);
    sample(7000); hand(-0.046f,0.526f); advance(30); hand(-0.046f,0.526f);
    advance(1); hand(-0.046f,0.526f);
    sample(8000); hand(-0.046f,0.526f);
    sample(9000); hand(0.175f,0.2f);
    core::store(0x83E52F8C,1,4); ctx.r4.u64=frame; sub_827707B0(ctx,memory.base());
    CHECK(core::load(frame+48+32+11*16+4,4)==0 && core::load(frame+48+352+11*4,4)==0); // The arms send nothing in a race.
    sample(10000); sub_827707B0(ctx,memory.base());
    sample(11000); sub_827707B0(ctx,memory.base());
    core::store(0x83E52F8C,0,4); hand(-0.046f,0.526f); // Race consumed the START edge.
    menu(); advance(31);
    core::store(page+320,16,4); menu(); // A P2 page must not refresh P1 ownership.
    sample(12000); hand(-0.046f,0.526f);
    sample(13000); hand(0.175f,0.2f);
    core::store(page+320,0,4); menu(); hand(-0.046f,0.526f); // P1 takes the hand back.
    advance(31); core::store(page+344,5,4); menu(); // Inactive P1 pages do not own input.
    sample(14000); hand(-0.046f,0.526f);
    sample(15000); hand(0.175f,0.2f);
    sample(16000); hand(-0.046f,0.526f); // B cancels an existing hold.
    sample(17000); hand(-0.046f,0.526f); // Releasing B alone does not rearm START.
    sample(18000); hand(-0.046f,0.526f);
    sample(19000); hand(-0.046f,0.526f); // A simultaneous B/START edge also stays off SKIP.
    sample(20000); hand(-0.046f,0.526f);
    sample(21000); hand(0.175f,0.2f);
}
static void check_hud_toggle(PPCContext& ctx,GuestMemory& memory,const std::filesystem::path& fixture) {
    const auto script=fixture.parent_path()/"hud_toggle.txt";
    _putenv_s("CORE_INPUT_SCRIPT",script.string().c_str()); core::initialize_input_script();
    core::input_script()->anchor(core::InputAnchor::menu_ready,0);
    constexpr uint32_t hud=0x2A000, root=0x2B000, race=0x2C000, controller=0x2C800;
    core::store(hud+4,root,4); core::store(hud+68,3,4); core::store(0x83E52FA0,root,4);
    core::store(0x83E52F8C,race,4); core::store(race+80,controller,4); core::store(controller+2088,0,4);
    const auto advance=[&] { ctx.r3.u64=0x11000; sub_82494658(ctx,memory.base()); };
    const auto input=[&](uint64_t tick) { CHECK(core::input_script()->sample(tick).empty()); advance(); };
    const auto update=[&] { ctx.r3.u64=hud; sub_823FAEC0(ctx,memory.base()); };
    const auto game=[&](uint32_t mode) { ctx.r3.u64=root; ctx.r4.u64=mode; ctx.r5.u64=0; sub_82408998(ctx,memory.base()); };
    hud_calls.clear();
    for (unsigned i=0;i<40;++i) advance(); // Earlier dialogs and rings are past.
    input(0); update(); CHECK(hud_calls.empty()); // Nothing pressed yet.
    input(1000); update(); CHECK(hud_calls.size()==1 && hud_calls[0]==std::pair(root,1u)); // Up: hidden.
    CHECK(core::load(0x11000+5440,4)==0); // The press is not the word "up".
    hud_calls.clear(); update(); CHECK(hud_calls.empty());
    game(0); CHECK(hud_calls.empty()); // The game's show is dropped while hidden...
    ctx.r3.u64=0x7000; ctx.r4.u64=0; sub_82408998(ctx,memory.base()); // ...on the HUD root only.
    CHECK(hud_calls.size()==1 && hud_calls[0].first==0x7000);
    hud_calls.clear();
    input(2000); input(3000); update(); CHECK(hud_calls.size()==1 && hud_calls[0]==std::pair(root,0u));
    hud_calls.clear();
    core::store(controller+2088,0x2C900,4); // Paused: Up belongs to the pause menu and speaks.
    input(4000); input(5000); update(); CHECK(hud_calls.empty() && core::load(0x11000+5440,4)!=0);
    core::store(controller+2088,0,4);
    input(6000); input(7000); update(); CHECK(hud_calls.size()==1 && hud_calls[0]==std::pair(root,1u));
    hud_calls.clear(); core::store(0x83E52F8C,0,4); // The race ends while hidden.
    input(8000); update(); CHECK(hud_calls.empty());
    game(0); CHECK(hud_calls.size()==1); // The next race's show passes.
    core::store(hud+68,0,4); core::store(0x83E52FA0,0,4);
    hud_calls.clear();
}
static void check_scene_hold(PPCContext& ctx,GuestMemory& memory,const std::filesystem::path& fixture) {
    const auto script=fixture.parent_path()/"scene_hold.txt";
    _putenv_s("CORE_INPUT_SCRIPT",script.string().c_str()); core::initialize_input_script();
    core::input_script()->anchor(core::InputAnchor::menu_ready,0);
    constexpr uint32_t scene=0x2D000, clock=0x2D800, step=0x2D900;
    core::store(0x83E516A0,clock,4); core::store(clock+24,step,4); core::store(step+40,0x3F800000,4);
    core::store(scene+940,0,4); core::store(scene+944,0,4); core::store(0x83E52F8C,0,4);
    const auto frame=[&](uint64_t tick) {
        CHECK(core::input_script()->sample(tick).empty());
        ctx.r3.u64=0x11000; sub_82494658(ctx,memory.base());
        ctx.r3.u64=scene; sub_823DC2D0(ctx,memory.base());
        return ctx.r3.u32;
    };
    CHECK(frame(0)==0 && frame(1000)==0); // X down before the scene.
    CHECK(frame(2000)==0); // Released: armed.
    for (unsigned i=0;i<44;++i) CHECK(frame(3000+i*1000)==1);
    CHECK(std::bit_cast<float>(uint32_t(core::load(scene+944,4)))==44.0f);
    CHECK(frame(47000)==2); // The 45th update.
    core::store(scene+940,0,4); core::store(scene+944,0,4); // 823DB7F8 does this.
    CHECK(frame(48000)==0); // Released at 48000.
    core::store(0x83E52F8C,1,4);
    for (unsigned i=0;i<50;++i) CHECK(frame(49000+i*1000)==0); // X held in a race is never a skip.
    core::store(0x83E52F8C,0,4);
}
static void check_relay(PPCContext& ctx,GuestMemory& memory,const std::filesystem::path& fixture) {
    const auto script=fixture.parent_path()/"relay.txt";
    _putenv_s("CORE_INPUT_SCRIPT",script.string().c_str()); core::initialize_input_script();
    core::input_script()->anchor(core::InputAnchor::menu_ready,0);
    constexpr uint32_t racer=0x2E000, frame=0x10000;
    core::store(0x83E515E7,3,1); core::store(0x83E53160,racer,4); core::store(0x83E52F8C,1,4);
    core::store(racer+0x1C4,5,4);
    const auto input=[&](uint64_t tick) {
        CHECK(core::input_script()->sample(tick).empty());
        ctx.r3.u64=0x11000; sub_82494658(ctx,memory.base());
    };
    const auto skeleton=[&] {
        ctx.r4.u64=frame; sub_827707B0(ctx,memory.base()); CHECK(ctx.r3.u32==0);
        return std::pair(uint32_t(core::load(frame+48,4)),uint32_t(core::load(frame+48+4,4)));
    };
    input(0); CHECK(skeleton()==std::pair(2u,1u));
    input(1000); CHECK(core::load(0x11000+5440,4)!=0 && skeleton()==std::pair(2u,1u)); // A while racing is only A.
    input(2000); core::store(racer+0x1C4,3,4); input(3000); // Arrives at the gate, then A.
    CHECK(core::load(0x11000+5440,4)==0); // The swap is not spoken.
    for (unsigned i=0;i<45;++i) CHECK(skeleton().first==0);
    auto seen=skeleton(); CHECK(seen==std::pair(2u,3u) && core::load(frame+48+8,4)==0xFFFFFFFF);
    identity_expected=3; callback_throws=false; const unsigned before=callbacks;
    ctx.r3.u64=3; ctx.r4.u64=0; ctx.r5.u64=0x82210000; ctx.r6.u64=123; ctx.r1.u64=0x28000;
    sub_82764620(ctx,memory.base()); CHECK(ctx.r3.u32==0x8000000A && callbacks==before+1);
    identity_expected=1;
    seen=skeleton(); CHECK(seen==std::pair(2u,3u) && core::load(frame+48+8,4)==0xFFFFFFFE);
    core::store(0x83E515E7,0,1); input(4000); // Leaving the mode: player one again, as identified at first.
    seen=skeleton(); CHECK(seen==std::pair(2u,1u) && core::load(frame+48+8,4)==(core::profile_for(0) ? 0u : 0xFFFFFFFEu));
    // Nobody bound in a race: the empty record does not take the player's place, the game's next binding does.
    constexpr uint32_t box=0x2E800, rec=0x2F000;
    memory.commit(0x30000,0x1000);
    core::store(0x83E52F88,box,4); core::store(box+120,0,4);
    ctx.r3.u64=0; sub_82438930(ctx,memory.base()); CHECK(core::load(box+120,4)==0);
    core::store(box+120,rec,4); core::store(rec+768,0x1234,4);
    ctx.r3.u64=0; sub_82438930(ctx,memory.base());
    CHECK(core::load(box+120,4)==0x71730000 && core::load(0x71730000+768,4)==0x1234);
    core::store(0x83E52F8C,0,4); sub_82438930(ctx,memory.base()); CHECK(core::load(box+120,4)==rec);
    core::store(0x83E52F88,0,4); core::store(0x83E53160,0,4);
}
static void check_second_player(PPCContext& ctx,GuestMemory& memory,const std::filesystem::path& fixture) {
    const auto script=fixture.parent_path()/"second_player.txt";
    _putenv_s("CORE_INPUT_SCRIPT",script.string().c_str()); core::initialize_input_script();
    core::input_script()->anchor(core::InputAnchor::menu_ready,0);
    constexpr uint32_t frame=0x10000, box=0x2E800, first=0x2F000, second=0x31000, results=0x17000, entries=0x17100;
    constexpr uint32_t first_object=0x2D000, second_object=0x2D100, vtable=0x2D200, first_source=0x2D300, second_source=0x2D400;
    memory.commit(0x30000,0x4000);
    core::store(0x83E515E7,0,1); core::store(0x83E52F8C,0,4); core::store(0x83E52F88,box,4);
    core::store(box+120,first,4); core::store(box+124,second,4);
    core::store(0x83E53810,0x821AAA50,4); core::store(0x83E53838,0x3F800000,4); core::store(0x83E53834,0x3C888889,4);
    core::store(first_source,first_object,4); core::store(second_source,second_object,4);
    core::store(first_object,vtable,4); core::store(second_object,vtable,4); core::store(vtable+4,0x82918418,4);
    core::store(first_object+4,0x71730000,4); core::store(second_object+4,second,4);
    core::store(results,entries,4); core::store(results+8,0,4);
    const auto update=[&] { ctx.r3.u64=0x83E53810; sub_824B1588(ctx,memory.base()); };
    const auto slots=[&] {
        ctx.r4.u64=frame; sub_827707B0(ctx,memory.base());
        return std::pair(uint32_t(core::load(frame+48+448,4)),uint32_t(core::load(frame+48+448+4,4)));
    };
    update(); CHECK(!core::input_script()->second_present() && slots().first==0); // One pad: nobody in slot 1.
    update(); CHECK(core::input_script()->second_present() && slots()==std::pair(2u,2u)); // Pad 2 is there.
    CHECK(core::load(frame+48+448+8,4)==0xFFFFFFFF); // Not yet identified.
    identity_expected=2; callback_throws=false;
    ctx.r3.u64=2; ctx.r4.u64=0; ctx.r5.u64=0x82210000; ctx.r6.u64=123; ctx.r1.u64=0x28000;
    sub_82764620(ctx,memory.base()); CHECK(ctx.r3.u32==0x8000000A);
    identity_expected=1;
    slots(); CHECK(core::load(frame+48+448+8,4)==0xFFFFFFFE);
    const uint32_t first_enrollment=uint32_t(core::load(frame+48+8,4));
    core::store(0x83E52F8C,1,4);
    update(); ctx.r3.u64=0; sub_82438930(ctx,memory.base()); // The race starts: pad 1 is forward, pad 0 is not.
    CHECK(core::load(box+120,4)==0x71730000);
    const auto forward=[&](uint32_t source) {
        ctx.r3.u64=0x16000; ctx.r4.u64=source; ctx.r5.u64=results; sub_822C9A80(ctx,memory.base());
        return ctx.r3.u32;
    };
    CHECK(forward(first_source)==0 && forward(second_source)==1); // The source picks the player.
    // The second player's record carries their own lean and A; the first's the first's.
    CHECK(std::bit_cast<float>(uint32_t(core::load(second+40,4)))==1.0f); // Written after the manager's update.
    CHECK(std::bit_cast<float>(uint32_t(core::load(0x71730000+40,4)))==0.0f);
    core::store(second+40,0,4);
    ctx.r3.u64=second_source; sub_822C6200(ctx,memory.base()); // The live lean reader gets the second player's own controls.
    CHECK(std::bit_cast<float>(uint32_t(core::load(second+40,4)))==1.0f);
    ctx.r3.u64=first_source; sub_822C6200(ctx,memory.base());
    CHECK(std::bit_cast<float>(uint32_t(core::load(0x71730000+40,4)))==0.0f);
    CHECK(core::load(frame+48+8,4)==first_enrollment);
    // Tag Race: the team's first two racers, and both pads' LT. Pad 1 holds it in the fixture; pad 0 joins at 2000.
    constexpr uint32_t team=0x32000, list=0x32100, racer_a=0x32200, racer_b=0x32300, hands=0x32400;
    core::store(0x83E52FDC,team,4); core::store(team+20,2,4); core::store(team+36,list,4); core::store(team+40,list+8,4);
    core::store(list,racer_a,4); core::store(list+4,racer_b,4); core::store(racer_a+108,3,4); core::store(racer_b+108,0,4);
    const auto hold=[&] {
        core::store(entries+20,0,4); core::store(hands+76,0,4);
        ctx.r3.u64=hands; ctx.r5.u64=results; sub_822C8D88(ctx,memory.base());
        return ctx.r3.u32;
    };
    CHECK(hold()==2 && core::load(hands+76,4)==2 && core::load(entries+20,4)==0); // Only pad 1 holds LT.
    update(); CHECK(core::input_script()->poll(0).state.lt==255);
    CHECK(hold()==1 && core::load(hands+76,4)==1 && core::load(entries+20,4)==0x200);
    core::store(racer_b+108,1,4); CHECK(hold()==2 && core::load(entries+20,4)==0); // The second racer cannot.
    core::store(racer_b+108,0,4);
    CHECK(hands_originals==0);
    update(); CHECK(!core::input_script()->second_present()); // Pad 1 is lost in the race...
    CHECK(slots().first==2); // ...the player stays, neutral, not the first pad's.
    CHECK(forward(second_source)==0);
    CHECK(hold()==2); // ...and lets go.
    core::store(0x83E52F8C,0,4); ctx.r3.u64=0; sub_82438930(ctx,memory.base());
    update(); CHECK(slots().first==0); // The race over and the pad gone: slot 1 is empty again.
    ctx.r3.u64=hands; sub_822C8D88(ctx,memory.base()); CHECK(ctx.r3.u32==7 && hands_originals==1); // One pad: the game's own question.
    core::store(0x83E52F88,0,4);
}
static void check_gp_observer(PPCContext& ctx,GuestMemory& memory) {
    constexpr uint32_t object=0x20000, controller=0x21000;
    for (uint32_t i=0;i<0x2000;i+=128) core::zero(object+i,128);
    core::store(0x83E52F8C,object,4); core::store(object+80,controller,4);
    core::store(controller,0x8219ECF0,4); core::store(controller+12,1,4);
    core::store(controller+332,1,4); core::store(controller+8,9,4);
    ctx.r3.u64=object; sub_82246818(ctx,memory.base());
    ctx.r3.u64=controller; sub_8224E2E0(ctx,memory.base());
    CHECK(core::race_snapshot().phase==9 && !core::analysis_race.load());
    for (unsigned i=1;i<=300;++i) {
        core::store(controller+8,i==300 ? 11 : 10,4);
        core::store(controller+280,std::bit_cast<uint64_t>(i==300 ? 0.0 : 5000-i*(1000.0/60)),8);
        ctx.r3.u64=controller; sub_8224E2E0(ctx,memory.base());
    }
    CHECK(core::race_snapshot().countdown_tick==300);
    core::store(controller+88,std::bit_cast<uint64_t>(1000.0/60),8);
    ctx.r3.u64=controller; sub_8224E2E0(ctx,memory.base());
    CHECK(core::analysis_race.load() && core::race_snapshot().race_tick==1);
    for (auto [table,mode] : {std::pair{0x8219ECF0u,4u},std::pair{0x8219EB78u,1u},std::pair{0x8219EBE8u,4u}}) {
        core::store(controller,table,4); core::store(controller+12,mode,4);
        ctx.r3.u64=controller; sub_8224E2E0(ctx,memory.base());
        CHECK(!core::analysis_race.load());
    }
    core::store(controller,0x8219ECF0,4); core::store(controller+12,1,4);
    for (uint32_t offset : {140u,332u}) {
        core::store(controller+offset,offset==140 ? 1 : 2,4);
        ctx.r3.u64=controller; sub_8224E2E0(ctx,memory.base()); CHECK(!core::analysis_race.load());
        core::store(controller+offset,offset==140 ? 0 : 1,4);
    }
    core::store(0x83E52F8C,0,4);
}
static void check_live_hooks(PPCContext& ctx,GuestMemory& memory) {
    // Every added detector must still dispatch to its original in scripted mode.
    const unsigned before=originals;
    const auto watch=memory.watch(0x16000,4096);
    for (auto* function:{sub_822C8650,sub_822C8778,sub_822C9050,sub_822C9180,sub_822C9938,
            sub_822C9BF0,sub_822C9E90,sub_822CA518,sub_822CA6B0,sub_822CA810,sub_822CAC90,
            sub_822CB0B8,sub_822CB340,sub_822CB840,sub_822CBD28,sub_822CBF30,sub_822CC2D0,
            sub_822CC590,sub_822CC8F0,sub_822CCD98,sub_822CD068,sub_822CD3F0,sub_822CD638,
            sub_822CD960,sub_822CDDB0,sub_822CDEE0,sub_822CE118}) {
        ctx.r3.u64=0x16000; function(ctx,memory.base());
    }
    CHECK(originals==before+27 && !memory.written_since(watch));
    _putenv_s("CORE_INPUT_LIVE","1"); core::initialize_input_script();
    CHECK(core::input_script()->live()); // No hardware polling in this fixture.
    constexpr uint32_t manager=0x25000;
    core::store(manager+488,1,4); core::store(manager+496,0,4); core::store(manager+500,4,4);
    for (unsigned i=0;i<30;++i) {
        ctx.r3.u64=manager+36; ctx.r4.u64=0x1234; ctx.lr=0x888;
        sub_824578F0(ctx,memory.base());
        CHECK(ctx.r3.u32==0x55 && ctx.r4.u32==0x1234 && ctx.lr==0x888);
        CHECK(menu_service_calls==(i==29 ? 1u : 0u));
    }
    menu_services=true;
    ctx.r3.u64=manager+36; sub_824578F0(ctx,memory.base()); CHECK(menu_service_calls==2);
    menu_services=false;
    for (unsigned rate:{1u,2u,3u,4u}) {
        core::active_logic_rate.store(rate);
        for (unsigned i=1;i<=120*rate;++i) {
            ctx.r3.u64=manager+4*rate; sub_82463808(ctx,memory.base()); CHECK(ctx.r3.u32==(i==120*rate ? 0u : 1u));
        }
    }
    for (unsigned rate:{1u,2u,3u,4u}) {
        core::active_logic_rate.store(1);
        for (unsigned i=0;i<60;++i) {ctx.r3.u64=manager+32*rate;sub_82463808(ctx,memory.base());CHECK(ctx.r3.u32==1);}
        core::active_logic_rate.store(rate);
        for (unsigned i=1;i<=60*rate;++i) {ctx.r3.u64=manager+32*rate;sub_82463808(ctx,memory.base());CHECK(ctx.r3.u32==(i==60*rate?0u:1u));}
    }
    core::active_logic_rate.store(1);
    ctx.r3.u64=0xFFFFFFFE; ctx.r4.u64=0x16000; ctx.lr=0x82491460;
    sub_82764728(ctx,memory.base());
    CHECK(ctx.r3.u32==0 && core::load(0x16000,4)==254 && core::load(0x16004,4)==0);
    core::store(0x83E52F88,0x14000,4); core::store(0x14078,0x18000,4); core::store(0x83E52F8C,1,4);
    sub_82438930(ctx,memory.base());
    core::store(0x17000,0x17100,4); core::store(0x17008,0,4);
    ctx.r3.u64=0x16000; ctx.r5.u64=0x17000; sub_822C9050(ctx,memory.base());
    CHECK(ctx.r3.u32==2 && core::load(0x16000+88,4)==1 && core::load(0x16000+92,4)==1);
    core::store(0x17008,UINT32_MAX,4);
    ctx.r3.u64=0x16000; ctx.r5.u64=0x17000;
    bool rejected=false;
    try { sub_822C9050(ctx,memory.base()); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected);
    _putenv_s("CORE_INPUT_LIVE","");
}
int main(int argc,char** argv) try {
    CHECK(argc==2);
    _putenv_s("CORE_INPUT_LIVE","0");
    GuestMemory memory;
    GuestThreadState thread; thread.memory=&memory; guest_thread=&thread;
    memory.commit(0x10000,0x20000); memory.commit(0x83E50000,0x10000);
    PPCContext ctx{}; core::initialize_context(ctx); core::initialize_functions();
    CHECK(!core::input_script()); check_loadgate(ctx,memory); check_game_patches(ctx,memory);
    core::store(0x10000+2408,2,4); ctx.r3.u64=0x10000;
    sub_822B72E0(ctx,memory.base());
    CHECK(preparation_originals==1 && core::load(0x10000+2408,4)==2 && ctx.r3.u32==0x55);
    sub_822C9A80(ctx,memory.base()); CHECK(ctx.r3.u32==42);
    sub_822CAF48(ctx,memory.base()); CHECK(ctx.r3.u32==43 && acceleration_originals==2);
    ctx.r3.u64=0x10000; ctx.r1.u64=0x28000;
    sub_8276FD88(ctx,memory.base()); sub_8276DF30(ctx,memory.base());
    sub_82770668(ctx,memory.base()); sub_8276FEE0(ctx,memory.base());
    sub_827707B0(ctx,memory.base()); sub_82764620(ctx,memory.base());
    sub_82438930(ctx,memory.base()); sub_82494658(ctx,memory.base());
    sub_824B1588(ctx,memory.base()); CHECK(originals==9);
    sub_823EF348(ctx,memory.base()); CHECK(originals==10 && ctx.r3.u32==3);
    ctx.r3.u64=0x21000; sub_8224E2E0(ctx,memory.base()); CHECK(originals==11);
    _putenv_s("CORE_INPUT_SCRIPT",argv[1]); core::initialize_input_script();
    CHECK(core::input_script()); check_game_patches(ctx,memory);
    ctx.r3.u64=0; sub_8276FD88(ctx,memory.base()); CHECK(ctx.r3.u32==0 && originals==11);
    ctx.r4.u64=0; sub_827707B0(ctx,memory.base()); CHECK(ctx.r3.u32==0x80004003);
    ctx.r4.u64=0x10000; sub_827707B0(ctx,memory.base());
    CHECK(ctx.r3.u32==0 && core::load(0x10030,4)==2 && core::load(0x10038,4)==0xFFFFFFFF);
    ctx.r3.u64=1; ctx.r4.u64=1; sub_82764620(ctx,memory.base()); CHECK(ctx.r3.u32==0x80070057);
    ctx.r3.u64=1; ctx.r4.u64=0; ctx.r5.u64=0x82210000; ctx.r6.u64=123; ctx.lr=0x888;
    sub_82764620(ctx,memory.base());
    CHECK(callbacks==1 && ctx.r3.u32==0x8000000A && ctx.r5.u32==0x82210000 && ctx.r1.u32==0x28000 && ctx.lr==0x888);
    callback_throws=true; ctx.r3.u64=1;
    bool failed=false; try { sub_82764620(ctx,memory.base()); } catch (const std::runtime_error&) { failed=true; }
    CHECK(failed && ctx.r5.u32==0x82210000 && ctx.r1.u32==0x28000 && ctx.lr==0x888);
    ctx.r4.u64=0x10000; sub_827707B0(ctx,memory.base()); CHECK(core::load(0x10038,4)==(core::profile_for(0) ? 0u : 0xFFFFFFFEu));
    event=std::shared_ptr<void>(CreateEventW(nullptr,FALSE,FALSE,nullptr),[](void* handle) { CloseHandle(handle); }); CHECK(event.get());
    ctx.r3.u64=99; failed=false;
    try { sub_82770668(ctx,memory.base()); } catch (const std::runtime_error&) { failed=true; } CHECK(failed);
    ctx.r3.u64=77; sub_82770668(ctx,memory.base()); CHECK(ctx.r3.u32==0);
    CHECK(WaitForSingleObject(event.get(),1000)==WAIT_OBJECT_0);
    sub_8276FEE0(ctx,memory.base()); ResetEvent(event.get()); CHECK(WaitForSingleObject(event.get(),75)==WAIT_TIMEOUT);
    core::store(0x83E53810,0x821AAA50,4); core::store(0x83E53838,0x3F800000,4); core::store(0x83E53834,0x3C888889,4);
    core::input_menu_ready(); ctx.r3.u64=0x83E53810; sub_824B1588(ctx,memory.base());
    CHECK(core::input_script()->poll(1).state.lx==-32768);
    ctx.r3.u64=0x11000; sub_82494658(ctx,memory.base());
    const uint32_t word=uint32_t(core::load(0x11000+5440,4));
    CHECK(word && core::load(word,2)=='s' && core::load(word+8,2)=='t' && core::load(word+10,2)==0);
    CHECK(core::load(0x11000+5444,4)==0x3F800000 && core::load(0x11000+5448,4)==2);
    ctx.r3.u64=0x11000; sub_82494658(ctx,memory.base()); CHECK(core::load(0x11000+5440,4)==0);
    core::store(0x83E52F88,0x14000,4); core::store(0x83E52F8C,1,4); core::store(0x14078,0x18000,4);
    core::store(0x18000+1000,0x12345678,4);
    sub_82438930(ctx,memory.base()); CHECK(core::load(0x14078,4)==0x71730000 && core::load(0x71730000+1000,4)==0x12345678);
    core::store(0x83E52F8C,0,4); sub_82438930(ctx,memory.base()); CHECK(core::load(0x14078,4)==0x18000);
    const auto dialog_fixture=std::filesystem::path(argv[1]).parent_path()/"dialog.txt";
    _putenv_s("CORE_INPUT_SCRIPT",dialog_fixture.string().c_str()); core::initialize_input_script();
    constexpr uint32_t dialog=0x12000;
    core::store(0x83E52E18,0x12345678,4); core::store(dialog+124,4,4);
    const auto update=[&] {
        ctx.r3.u64=0x83E53810; sub_824B1588(ctx,memory.base());
        ctx.r3.u64=0x11000; sub_82494658(ctx,memory.base());
    };
    const auto choose=[&](uint32_t hand=0x13000) {
        ctx.r3.u64=dialog; ctx.r4.u64=hand; ctx.r5.u64=42; ctx.lr=0x888;
        sub_823EF348(ctx,memory.base());
        CHECK(ctx.r4.u32==hand && ctx.r5.u32==42 && ctx.lr==0x888);
        return ctx.r3.u32;
    };
    update(); CHECK(choose()==3); // Observe the question before its answer edge.
    update(); CHECK(core::load(0x11000+5440,4)==0);
    CHECK(choose(0)==3 && sounds==0); // No hand: original path, edge preserved.
    expected_sound=8; CHECK(choose()==1 && sounds==1);
    CHECK(choose()==3 && sounds==1); // One choice per edge.
    update(); CHECK(choose()==3 && sounds==1); // A held B never repeats.
    update(); CHECK(choose()==3);
    update(); expected_sound=16; CHECK(choose()==0 && sounds==2);
    CHECK(core::load(0x11000+5440,4)==0);
    update(); core::store(dialog+124,3,4); CHECK(choose()==3);
    update(); CHECK(choose()==2 && sounds==3); // X confirms a single-button dialog.
    CHECK(core::load(0x11000+5440,4)==0);
    update(); CHECK(choose()==3);
    update(); CHECK(choose()==3); // B is spoken, not consumed, for layout 3.
    const uint32_t back=uint32_t(core::load(0x11000+5440,4));
    CHECK(back && core::load(back,2)=='b');
    update();
    update(); CHECK(core::load(0x11000+5440,4)==0); // Still recent at two updates.
    update();
    update(); // Last question was four updates ago: A speaks again.
    const uint32_t ok=uint32_t(core::load(0x11000+5440,4));
    CHECK(ok && core::load(ok,2)=='o' && core::load(ok+2,2)=='k');
#ifdef CORE_IMPORT_METRICS
    memory.commit(0x82B05000,0x1000); core::store(0x82B0569F,1,1);
    constexpr uint32_t object=0x20000, controller=0x21000;
    core::store(0x83E52F8C,object,4); core::store(object+80,controller,4);
    core::store(controller,0x8219EB78,4); core::store(controller+12,4,4);
    core::store(controller+332,1,4); core::store(controller+8,9,4); core::store(0x83E53814,0x3F800000,4);
    ctx.r3.u64=object; sub_82246818(ctx,memory.base());
    ctx.r3.u64=controller; sub_8224C8B0(ctx,memory.base()); CHECK(!core::analysis_race.load());
    for (unsigned i=1;i<=300;++i) {
        core::store(controller+8,i==300 ? 11 : 10,4);
        core::store(controller+280,std::bit_cast<uint64_t>(i==300 ? 0.0 : 5000-i*(1000.0/60)),8);
        ctx.r3.u64=controller; sub_8224C8B0(ctx,memory.base());
    }
    CHECK(!core::analysis_race.load() && core::race_snapshot().countdown_tick==300);
    // No HUD getter call: the controller update must publish live elapsed time.
    constexpr uint32_t rider=0x10000, rider_manager=0x29000, aggregate_manager=0x29200;
    constexpr uint32_t aggregate=0x29400, progress_record=0x29500;
    core::store(0x83E52FDC,rider_manager,4); core::store(rider_manager+20,1,4);
    core::store(rider_manager+36,0x29100,4); core::store(rider_manager+40,0x29104,4);
    core::store(0x29100,rider,4); core::store(rider+3324,0,4); core::store(rider+2460,7,4);
    core::store(rider+288,std::bit_cast<uint32_t>(10.f),4);
    core::store(rider+292,std::bit_cast<uint32_t>(20.f),4);
    core::store(rider+296,std::bit_cast<uint32_t>(30.f),4);
    core::store(aggregate_manager+4,0x29300,4); core::store(aggregate_manager+8,0x29304,4);
    core::store(0x29300,aggregate,4); core::store(aggregate,0x821A4CE4,4);
    core::store(aggregate+76,progress_record,4); core::store(aggregate+80,progress_record+880,4);
    core::store(progress_record,7,4); core::store(progress_record+844,1,4);
    // Leave snapshot+808 frozen at zero throughout: it is not the live clock.
    core::store(0x83E52F84,0,4);
    FILE* progress_trace=std::tmpfile(); CHECK(progress_trace);
    core::flush_diagnostics(); const int progress_stderr=_dup(_fileno(stderr)); CHECK(progress_stderr>=0);
    CHECK(_dup2(_fileno(progress_trace),_fileno(stderr))==0);
    for (unsigned i=1;i<=3601;++i) {
        if (i==61 || i==121 || i==181) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1050));
            core::store(0x83E52F84,aggregate_manager,4);
        }
        if (i==121) core::store(rider+288,std::bit_cast<uint32_t>(13.f),4);
        core::store(controller+88,std::bit_cast<uint64_t>(i*(1000.0/60)),8);
        const auto observation_watch=memory.watch(0x10000,0x20000);
        ctx.r3.u64=controller; sub_8224C8B0(ctx,memory.base());
        CHECK(!memory.written_since(observation_watch));
    }
    core::flush_diagnostics(); CHECK(_dup2(progress_stderr,_fileno(stderr))==0); _close(progress_stderr);
    std::rewind(progress_trace); char progress_text[8192]{};
    const auto progress_size=std::fread(progress_text,1,sizeof(progress_text)-1,progress_trace); std::fclose(progress_trace);
    const std::string progress_log(progress_text,progress_size);
    CHECK(progress_log.find("PLAYER_MOTION_UNAVAILABLE source=rider-or-aggregates\n")!=std::string::npos);
    const std::string prefix="PLAYER_PROGRESS record=0x00021030 elapsed_ms=";
    size_t progress_at=0; unsigned progress_samples=0; double previous_elapsed=0;
    while ((progress_at=progress_log.find(prefix,progress_at))!=std::string::npos) {
        const double elapsed=std::stod(progress_log.substr(progress_at+prefix.size()));
        CHECK(elapsed>previous_elapsed); previous_elapsed=elapsed; ++progress_samples; progress_at+=prefix.size();
    }
    CHECK(progress_samples==4);
    CHECK(progress_log.find("PLAYER_MOTION record=0x00029500 x=10.000000000 y=20.000000000 z=30.000000000 speed=0.000000000 lap=1\n")!=std::string::npos);
    CHECK(progress_log.find("PLAYER_MOTION record=0x00029500 x=13.000000000 y=20.000000000 z=30.000000000 speed=3.000000000 lap=1\n")!=std::string::npos);
    CHECK(progress_log.find("PLAYER_MOTION record=0x00029500 x=13.000000000 y=20.000000000 z=30.000000000 speed=0.000000000 lap=1\n")!=std::string::npos);
    CHECK(progress_log.find("PLAYER_INPUT pad_body=0 connected=")!=std::string::npos);
    CHECK(core::load(progress_record+808,8)==0);
    CHECK(core::analysis_race.load() && core::race_snapshot().race_tick==3601);
    auto watch=memory.watch(object,0x2000); core::check_race_lifetime(); CHECK(!memory.written_since(watch));
    core::store(controller+2088,0x24000,4); core::store(0x24000+123,1,1);
    ctx.r3.u64=controller; sub_8224C8B0(ctx,memory.base()); CHECK(!core::analysis_race.load());
    core::store(controller+2088,0,4); core::store(controller+88,std::bit_cast<uint64_t>(3602*(1000.0/60)),8);
    ctx.r3.u64=controller; sub_8224C8B0(ctx,memory.base()); CHECK(core::analysis_race.load());
    core::store(0x83E52F8C,0,4); core::check_race_lifetime(); CHECK(!core::analysis_race.load());
    constexpr uint32_t manager=0x25000;
    core::store(manager+40,4,4); core::store(manager+80,0x26000,4); core::store(manager+84,0x26008,4);
    core::store(0x26000,0x27000,4); core::store(0x27000+344,6,4);
    watch=memory.watch(manager,0x3000); ctx.r3.u64=manager+36;
    core::call_indirect(ctx,memory.base(),0x824578F0); CHECK(!memory.written_since(watch));
    // Title updates must log their dialog without calling the menu manager.
    FILE* trace=std::tmpfile(); CHECK(trace);
    core::flush_diagnostics();
    const int saved_stderr=_dup(_fileno(stderr)); CHECK(saved_stderr>=0);
    CHECK(_dup2(_fileno(trace),_fileno(stderr))==0);
    constexpr uint32_t title=0x28000;
    core::store(title+4,19,4); ctx.r3.u64=title;
    watch=memory.watch(title,4096);
    core::call_indirect(ctx,memory.base(),0x8244F880);
    core::call_indirect(ctx,memory.base(),0x8244F880);
    const bool unchanged=!memory.written_since(watch);
    core::store(title+4,20,4);
    watch=memory.watch(title,4096);
    core::call_indirect(ctx,memory.base(),0x8244F880);
    const bool dialog_unchanged=!memory.written_since(watch);
    core::flush_diagnostics(); CHECK(_dup2(saved_stderr,_fileno(stderr))==0); _close(saved_stderr);
    std::rewind(trace);
    char text[512]{}; const auto size=std::fread(text,1,sizeof(text)-1,trace); std::fclose(trace);
    const std::string log(text,size);
    CHECK(unchanged && dialog_unchanged);
    CHECK(log=="TITLE_STATE object=0x00028000 state=19 page=title tutorial_skip=0\n"
               "TITLE_STATE object=0x00028000 state=20 page=omochao-tutorial tutorial_skip=0\n");
#endif
    const auto forward_fixture=std::filesystem::path(argv[1]).parent_path()/"race_forward.txt";
    _putenv_s("CORE_INPUT_SCRIPT",forward_fixture.string().c_str()); core::initialize_input_script();
    core::store(0x83E52F88,0x14000,4); core::store(0x83E52F8C,0x20000,4);
    core::store(0x14078,0x18000,4);
    sub_82438930(ctx,memory.base());
    for (uint32_t state=0;state<=8;++state) {
        core::store(0x10000+2408,state,4); ctx.r3.u64=0x10000;
        sub_822B72E0(ctx,memory.base());
        CHECK(core::load(0x10000+2408,4)==(state>=2 && state<=6 ? 7 : state));
        CHECK(ctx.r3.u32==0x55);
    }
    preparation_next=2; core::store(0x10000+2408,1,4); ctx.r3.u64=0x10000;
    sub_822B72E0(ctx,memory.base()); CHECK(core::load(0x10000+2408,4)==7);
    preparation_next=~0u;
#ifdef CORE_IMPORT_METRICS
    {
        FILE* trace=std::tmpfile(); CHECK(trace);
        core::flush_diagnostics();
        const int saved=_dup(_fileno(stderr)); CHECK(saved>=0);
        CHECK(_dup2(_fileno(trace),_fileno(stderr))==0);
        core::store(0x10000+2408,4,4);
        for (unsigned i=0;i<3;++i) { ctx.r3.u64=0x10000; sub_822B72E0(ctx,memory.base()); }
        core::flush_diagnostics(); CHECK(_dup2(saved,_fileno(stderr))==0); _close(saved);
        std::rewind(trace); char text[512]{};
        const auto size=std::fread(text,1,sizeof(text)-1,trace); std::fclose(trace);
        CHECK(std::string(text,size)=="RACE_PREPARATION race=0x00010000 state=4\n"
              "NUI_RACE_PREPARATION skipped=4\nRACE_PREPARATION race=0x00010000 state=7\n");
    }
#endif
    // The manager's scratch body is distinct from the live player's record.
    constexpr uint32_t source=0x12000, live_object=0x13000, record=0x19000, results=0x17000, entries=0x17100;
    core::store(source,live_object,4); core::store(live_object+4,record,4);
    core::store(record+1000,0x12345678,4);
    core::store(results,entries,4); core::store(results+8,1,4);
    for (unsigned step=0;step<3;++step) {
        ctx.r3.u64=0x83E53810; sub_824B1588(ctx,memory.base());
        core::store(entries+84+4,0x10,4);
        for (auto* detector : {sub_822C9A80,sub_822CAF48}) {
            ctx.r3.u64=0x16000; ctx.r5.u64=results;
            detector(ctx,memory.base()); CHECK(ctx.r3.u32==(step==1 ? 1 : 0));
        }
        CHECK(core::load(entries+84+4,4)==(step==1 ? 0x8010 : 0x10));
        CHECK(core::load(entries+4,4)==0);
        ctx.r3.u64=source; sub_822C6200(ctx,memory.base());
        CHECK(ctx.r3.u32==record && core::load(record+1000,4)==0x12345678);
        CHECK(core::load(record+640,4)==(step==1 ? 0x40900000 : 0x3F800000));
        CHECK(core::load(record+644,4)==0x3F800000);
    }
    core::store(record+640,0x12345678,4);
    ctx.r3.u64=live_object; sub_82918418(ctx,memory.base());
    CHECK(core::load(record+640,4)==0x12345678); // No replay outside the live consumer.
    source_throws=true; ctx.r3.u64=source; failed=false;
    try { sub_822C6200(ctx,memory.base()); } catch (const std::runtime_error&) { failed=true; }
    CHECK(failed); source_throws=false;
    core::store(record+640,0x12345678,4); ctx.r3.u64=live_object;
    sub_82918418(ctx,memory.base()); CHECK(core::load(record+640,4)==0x12345678);
    core::store(results+8,UINT32_MAX,4); ctx.r5.u64=results; failed=false;
    try { sub_822C9A80(ctx,memory.base()); } catch (const std::runtime_error&) { failed=true; }
    CHECK(failed);
    check_gp_observer(ctx,memory);
    check_scene_cursor(ctx,memory,std::filesystem::path(argv[1]).parent_path()/"scene_skip.txt");
    check_hud_toggle(ctx,memory,argv[1]);
    check_scene_hold(ctx,memory,argv[1]);
    check_relay(ctx,memory,argv[1]);
    check_second_player(ctx,memory,argv[1]);
    check_live_hooks(ctx,memory);
    core::stop_nui_input(); guest_thread=nullptr;
    std::cout<<"NUI fallback / skeleton / identity ABI / event / speech / body hooks passed\n";
} catch (const std::exception& error) { core::stop_nui_input(); std::cerr<<error.what()<<'\n'; return 1; }
