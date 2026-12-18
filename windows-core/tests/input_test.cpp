// SPDX-License-Identifier: GPL-3.0-or-later
#include "input_script.h"
#include "nui_input.h"
#include "race_progress.h"
#include <bit>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <thread>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
static core::InputScript parse(const std::string& text) { std::istringstream input(text); return core::parse_input_script(input); }
static void rejected(const std::string& text,unsigned line) {
    try { parse(text); } catch (const std::runtime_error& e) {
        CHECK(std::string(e.what()).find("line "+std::to_string(line)+":")!=std::string::npos); return;
    }
    throw std::runtime_error("invalid script accepted");
}
static uint32_t word(const uint8_t* p) { return (uint32_t(p[0])<<24)|(uint32_t(p[1])<<16)|(uint32_t(p[2])<<8)|p[3]; }
static void bindings() {
    using namespace core;using A=InputAction;
    auto b=default_bindings(0);
    CHECK(b[A::a]=='Z' && b[A::b]=='X' && b[A::x]=='C' && b[A::y]=='V');
    CHECK(b[A::left_shoulder]=='Q' && b[A::right_shoulder]=='E' && b[A::left_trigger]=='R' && b[A::right_trigger]=='F');
    CHECK(b[A::start]==13 && b[A::back]==9 && !b[A::right_thumb] && !b[A::left_thumb]);
    for(unsigned i=0;i<input_action_count;++i)CHECK(input_action_from_name(input_action_name(A(i)))==A(i));
    CHECK(!input_action_from_name("A") && !input_action_from_name("unknown"));
    CHECK(key_from_name("z")=='Z' && key_from_name("Numpad 8")==0x68 && key_from_name("  Enter ")==13);
    CHECK(key_from_name("0")=='0');
    for(auto name:{"256","-1","unknown","enter","none",""})CHECK(!key_from_name(name));
    for(int key=0;key<256;++key) {
        b[A::a]=key;InputBindings roundtrip;read_keys(format_keys(b),roundtrip);CHECK(roundtrip.key==b.key);
    }
    b=default_bindings(0);read_keys(" a = Space ,b=Escape,unknown=Z,b=Backspace,start=none,right_thumb=F2,left_stick_up=W,a=H",b);
    CHECK(b[A::a]=='H' && b[A::b]==8 && !b[A::start] && b[A::right_thumb]==0x71 && b[A::left_stick_up]=='W');
    CHECK(b[A::x]=='C');read_keys("x=bad",b);CHECK(!b[A::x]);
    std::array<bool,256> pressed{};
    for(int key:std::array<int,8>{'H',32,27,8,'P',0x71,'U','O'}) {
        pressed={};pressed[key]=true;CHECK(!keyboard_pad(pressed,true).buttons);
    }
    pressed={};pressed['W']=pressed['D']=true;
    CHECK(!keyboard_pad(pressed,true).lx && !keyboard_pad(pressed,true).ly);
    CHECK(keyboard_pad(pressed,true,true).lx==32767 && keyboard_pad(pressed,true,true).ly==32767);
    b=default_bindings(0);read_keys("a=W,b=A,x=S,y=D,right_thumb=F2",b);const KeyboardBindings resolved(b);
    std::array<bool,256> polled{};
    for(unsigned i=0;i<resolved.poll_count;++i){CHECK(!polled[resolved.poll_keys[i]]);polled[resolved.poll_keys[i]]=true;}
    for(int key:b.key)if(key)CHECK(polled[key]);
    pressed={};pressed['W']=true;auto p=keyboard_pad(pressed,true,true,resolved);CHECK(p.buttons==0x1000 && !p.ly);
    pressed={};pressed[0xA0]=true;CHECK(keyboard_pad(pressed,true,true).buttons==0x80 && !keyboard_pad(pressed,true).buttons);
    CHECK(!keyboard_pad(pressed,true,true,resolved).buttons);
    pressed={};pressed[0x71]=true;CHECK(keyboard_pad(pressed,true,true,resolved).buttons==0x80);
    CHECK(!keyboard_pad(pressed,true,true).buttons);
    CHECK(polled[0xA2]);pressed={};pressed[0xA2]=true;
    CHECK(keyboard_pad(pressed,true,true).buttons==0x40 && !keyboard_pad(pressed,true).buttons);
    b[A::left_thumb]='O';const KeyboardBindings orbit(b);
    CHECK(!keyboard_pad(pressed,true,true,orbit).buttons);
    pressed={};pressed['O']=true;CHECK(keyboard_pad(pressed,true,true,orbit).buttons==0x40);
}
static void live_mapping() {
    core::PadState pad; pad.connected=true;
    std::array<bool,256> keys{};
    for (const auto [key,bits]:{std::pair{0x26,1}, {0x28,2}, {0x25,4}, {0x27,8},
            {'Z',0x1000}, {'X',0x2000}, {'C',0x4000}, {'V',0x8000}, {0x0D,0x10}, {0x09,0x20},
            {'Q',0x100}, {'E',0x200}}) {
        keys.fill(false); keys[key]=true;
        CHECK(core::keyboard_pad(keys,true).buttons==bits);
        CHECK(core::keyboard_pad(keys,false)==pad);
    }
    keys.fill(false); keys['R']=keys['F']=keys['I']=keys['J']=keys[0x26]=keys[0x27]=true;
    auto keyboard=core::keyboard_pad(keys,true);
    CHECK(keyboard.lt==255 && keyboard.rt==255 && keyboard.rx==-32768 && keyboard.ry==32767);
    CHECK(keyboard.lx==32767 && keyboard.ly==32767 && keyboard.buttons==9);
    pad.buttons=0x80;pad.rx=18000;
    const auto combined=core::combine_pads(pad,keyboard);
    CHECK(combined.buttons==(9|0x80) && combined.rx==-32768 && combined.rt==255);
    pad.buttons=0;pad.rx=0;
    keys['K']=keys['L']=keys[0x25]=keys[0x28]=true;
    keyboard=core::keyboard_pad(keys,true);
    CHECK(!keyboard.rx && !keyboard.ry && !keyboard.lx && !keyboard.ly);
    core::MenuPad menu;
    pad.lx=16384; CHECK(menu.update(pad,true)==0);
    pad.lx=16385; CHECK(menu.update(pad,true)==8);
    for (unsigned i=1;i<24;++i) CHECK(menu.update(pad,true)==0);
    CHECK(menu.update(pad,true)==8); // 400 ms after the first edge.
    for (unsigned i=0;i<5;++i) CHECK(menu.update(pad,true)==0);
    CHECK(menu.update(pad,true)==8); // 100 ms repeat.
    pad.lx=-32768; CHECK(menu.update(pad,true)==4);
    pad.buttons=0x1000; CHECK(menu.update(pad,true)==0x1000);
    for (unsigned i=0;i<60;++i) CHECK(!(menu.update(pad,true)&0x1000));
    pad={}; CHECK(menu.update(pad,true)==0);
    pad.connected=true; pad.lx=32767; CHECK(menu.update(pad,false)==0); // Steering never repeats in a race.
    pad.buttons=12; CHECK(menu.update(pad,true)==0 && core::ring_step(12)==0);
    CHECK(core::ring_step(4)==-1 && core::ring_step(8)==1 && core::ring_step(0)==0);
    CHECK(core::menu_shortcut_command(33)==15 && core::menu_shortcut_command(34)==16);
    CHECK(core::menu_shortcut_command(35)==49 && core::menu_shortcut_command(31)==0);
    CHECK(core::dialog_choice(0x4000,4,true)==-1 && core::dialog_choice(0x1000,4,true)==0);
    CHECK(core::dialog_choice(0x2000,4,true)==1 && core::dialog_choice(0x1000,3,true)==2);
    core::MenuProgress progress;
    core::MenuAction action{1,0,4};
    for (unsigned i=0;i<29;++i) CHECK(!progress.update(1,action,action,false));
    CHECK(progress.update(1,action,action,false));
    CHECK(!progress.update(1,action,action,true));
    for (unsigned i=0;i<29;++i) CHECK(!progress.update(1,action,action,false));
    auto advanced=action; advanced.elapsed=1;
    CHECK(!progress.update(1,action,advanced,false));
    CHECK(!progress.update(2,action,action,false));
}
static void hud_toggle() {
    core::HudToggle hud;
    constexpr uint32_t race=0x1000;
    CHECK(!hud.update(1,0,0,false) && hud.sync()==-1); // No race: nothing to hide.
    CHECK(!hud.update(0,0,race,false));
    CHECK(!hud.game_call(1) && !hud.game_call(0)); // The game's own calls pass while the HUD is wanted.
    CHECK(!hud.update(2,0,race,false) && !hud.update(1,0,race,true) && hud.sync()==-1); // Other buttons, and menus own the D-pad.
    CHECK(!hud.update(1,32767,race,false) && hud.sync()==-1); // The keyboard's Up arrow is the stick as well.
    CHECK(hud.update(1,0,race,false) && hud.hidden());
    CHECK(hud.sync()==1 && hud.sync()==-1);
    // Pause closes: its show is dropped and remembered, and comes back with the toggle.
    CHECK(!hud.game_call(1) && hud.game_call(0));
    CHECK(hud.update(1,0,race,false) && !hud.hidden() && hud.sync()==0 && hud.sync()==-1);
    // The game hid it while we also did: showing is left to the game's own next call.
    CHECK(hud.update(1,0,race,false) && hud.sync()==1);
    CHECK(!hud.game_call(1));
    CHECK(hud.update(1,0,race,false) && hud.sync()==-1 && !hud.game_call(0));
    CHECK(hud.update(1,0,race,false) && hud.sync()==1);
    // The race ends: back to shown, and the new race's calls pass.
    CHECK(!hud.update(0,0,0,false) && !hud.hidden());
    CHECK(!hud.update(0,0,race+4,false) && hud.sync()==-1 && !hud.game_call(0));
    CHECK(hud.update(1,0,race+4,false) && hud.sync()==1);
    hud.restart(); CHECK(!hud.hidden() && hud.sync()==-1 && !hud.game_call(0)); // The HUD restarted (Retry).
    std::array<bool,256> keys{}; keys['H']=true; CHECK(!core::keyboard_pad(keys,true).buttons && !core::keyboard_pad(keys,true).ly);
}
static void scene_hold() {
    core::SceneSkipHold hold;
    core::PadState pad; pad.connected=true;
    pad.buttons=0x4000;
    CHECK(!hold.update(pad,false,100) && !hold.update(pad,false,101)); // Down before the scene: not a hold.
    pad.buttons=0; CHECK(!hold.update(pad,false,102));
    pad.buttons=0x4000; CHECK(hold.update(pad,false,103));
    pad.buttons=0x10; CHECK(hold.update(pad,false,104));
    pad.buttons=0x4000; pad.rx=32767; CHECK(!hold.update(pad,false,105)); // X speeds the hand cursor up.
    pad.rx=0; CHECK(hold.update(pad,false,106));
    CHECK(!hold.update(pad,false,200)); // A gap (a race, a page): the same held button must be let go first.
    pad.buttons=0; CHECK(!hold.update(pad,true,201));
    pad.buttons=0x4000; CHECK(!hold.update(pad,true,202)); // Never in a race: a stroke, a kick dash.
    CHECK(!hold.update(pad,false,203));
    pad={}; CHECK(!hold.update(pad,false,204));
}
static void relay_swap() {
    using Event=core::RelaySwap::Event;
    core::RelaySwap relay;
    constexpr uint16_t a=0x1000, back=0x20;
    CHECK(relay.update(a,false,false,~0u,true)==Event::none && relay.frame().present); // Not a relay.
    CHECK(relay.update(a,true,false,~0u,false)==Event::none); // No swap point: A is A.
    CHECK(relay.update(0x4000,true,false,~0u,true)==Event::none);
    CHECK(relay.update(a,true,false,~0u,true)==Event::swap); // Character select asks.
    CHECK(relay.update(back,true,false,~0u,true)==Event::none); // Already swapping.
    for (unsigned i=0;i<44;++i) { const auto f=relay.frame(); CHECK(!f.present && f.tracking_id==1 && !f.forget); }
    auto last=relay.frame(); CHECK(!last.present && last.tracking_id==3 && last.forget); // 45 frames with nobody.
    last=relay.frame(); CHECK(last.present && last.tracking_id==3 && !last.forget);
    // In the race: one swap per arrival at the gate.
    CHECK(relay.update(a,true,true,5,false)==Event::none);
    CHECK(relay.update(a,true,true,4,false)==Event::none); // Only racing into the gate arms it.
    CHECK(relay.update(a,true,true,3,false)==Event::none);
    CHECK(relay.update(0,true,true,5,false)==Event::none);
    CHECK(relay.update(0,true,true,3,false)==Event::gate);
    CHECK(relay.update(0,true,true,3,false)==Event::none);
    CHECK(relay.update(back,true,true,3,false)==Event::swap);
    for (unsigned i=0;i<45;++i) relay.frame();
    CHECK(relay.frame().tracking_id==4);
    CHECK(relay.update(a,true,true,3,false)==Event::none); // The state reads 3 again: not a new arrival.
    CHECK(relay.update(a,true,true,4,false)==Event::none);
    CHECK(relay.update(a,true,true,5,false)==Event::none);
    CHECK(relay.update(0,true,true,3,false)==Event::gate);
    CHECK(relay.update(0,true,true,5,false)==Event::none);
    CHECK(relay.update(a,true,true,3,false)==Event::swap); // The press on arrival counts.
    CHECK(relay.update(0,false,false,~0u,false)==Event::left); // Leaving hands the sensor back to player one, mid-swap too.
    last=relay.frame(); CHECK(last.present && last.tracking_id==1);
    CHECK(relay.update(0,false,false,~0u,false)==Event::none);
    core::PadState pad; pad.connected=true;
    const auto bytes=core::skeleton_frame(pad,1,0,0xFFFFFFFF,false,false,nullptr,nullptr,3);
    CHECK(word(bytes.data()+48)==2 && word(bytes.data()+52)==3 && word(bytes.data()+56)==0xFFFFFFFF);
}
static void second_player() {
    core::SecondPadJoin join;
    core::PadState raw; raw.connected=true; raw.lx=100; raw.buttons=0x4000;
    CHECK(!join.update(raw).connected); // Connected and pressing X: nobody yet.
    raw.buttons=0x1000; auto joined=join.update(raw); CHECK(joined.connected && joined.lx==100 && joined.buttons==0x1000);
    raw.buttons=0; CHECK(join.update(raw).connected);
    CHECK(!join.update(core::PadState{}).connected);
    CHECK(!join.update(raw).connected); // Lost: joins again with a press.
    raw.buttons=0x10; CHECK(join.update(raw).connected);

    core::TwoPlayerRace race;
    race.update(true,false,false); CHECK(!race.active()); // Joined in a menu...
    race.update(true,true,false); CHECK(race.active());   // ...is there when the race starts.
    race.update(false,true,false); CHECK(race.active());  // Lost in the race: still a two-player race.
    race.update(false,false,false); CHECK(!race.active());
    race.idle();
    race.update(true,true,false); CHECK(!race.active());  // Joining during a race waits for the next.
    race.update(true,true,false); CHECK(!race.active());
    race.update(true,false,false); race.update(true,true,true); CHECK(!race.active()); // A relay has no second person.
    race.update(true,true,false); CHECK(!race.active());

    // One pad: slot 1 stays empty; two: the same body in slot 1, tracking id 2, its own enrollment and controls.
    core::PadState first; first.connected=true; first.ry=32767;
    auto bytes=core::skeleton_frame(first,1,0,0,true);
    CHECK(word(bytes.data()+48+448)==0 && word(bytes.data()+48)==2 && word(bytes.data()+48+12)==0);
    core::PadState other; other.connected=true;
    core::skeleton_second_slot(bytes,other,0xFFFFFFFE,true);
    const auto* slot=bytes.data()+48+448;
    CHECK(word(slot)==2 && word(slot+4)==2 && word(slot+8)==0xFFFFFFFE && word(slot+12)==1);
    CHECK(std::bit_cast<float>(word(bytes.data()+48+32+11*16+4))>.85f && std::bit_cast<float>(word(slot+32+11*16+4))==.3f);

    // Two RaceInputs hold separate state: one player's press is not the other's.
    core::RaceInput one, two;
    std::array<uint8_t,96> detector{}; std::array<uint8_t,84> result{}; std::array<uint8_t,108> source{}; std::array<uint8_t,8> shared{};
    core::PadState press; press.connected=true; press.buttons=0x1000;
    one.update(press,1.0f/60); two.update(core::PadState{},1.0f/60);
    press.buttons=0; one.update(press,1.0f/60); two.update(core::PadState{},1.0f/60);
    CHECK(one.detect(0x822C9050,detector,result,source,shared)==1);
    CHECK(two.detect(0x822C9050,detector,result,source,shared)==2);
}
static void tag_hands() {
    core::RaceInput first, second;
    core::PadState held; held.connected=true; held.lt=255;
    core::PadState light; light.connected=true; light.lt=30;
    CHECK(core::tag_hands(true,true,first,second)==2);
    first.update(held,1.0f/60); CHECK(core::tag_hands(true,true,first,second)==2); // One player's hand is no holding.
    second.update(light,1.0f/60); CHECK(core::tag_hands(true,true,first,second)==2); // The trigger's dead zone, as the body's +256.
    second.update(held,1.0f/60); CHECK(core::tag_hands(true,true,first,second)==1);
    CHECK(core::tag_hands(false,true,first,second)==2 && core::tag_hands(true,false,first,second)==2);
    second.update(core::PadState{},1.0f/60); CHECK(core::tag_hands(true,true,first,second)==2); // A lost pad lets go.
}
static void live_race_gestures() {
    core::RaceInput race;
    core::PadState pad; pad.connected=true;
    std::array<uint8_t,96> detector{};
    std::array<uint8_t,84> result{};
    std::array<uint8_t,108> source{};
    std::array<uint8_t,8> shared{};
    const auto detect=[&](uint32_t address) { result.fill(0); return race.detect(address,detector,result,source,shared); };
    pad.buttons=0x1000;
    for (unsigned i=0;i<5;++i) { race.update(pad,1.0f/60); CHECK(detect(0x822C8778)==0); }
    race.update(pad,1.0f/60); CHECK(detect(0x822C8778)==1 && word(result.data()+4)==0x7000);
    CHECK(detect(0x822CB840)==1 && word(result.data()+4)==0x7000);
    CHECK(detect(0x822CA6B0)==2); // Crouch must not masquerade as Side and suppress the jump.
    CHECK(detect(0x822C9180)==1 && word(result.data()+4)==0x40000);
    pad.buttons=0; race.update(pad,1.0f/60);
    CHECK(detect(0x822C9050)==1 && word(detector.data()+88)==~0u && word(result.data()+4)==0x200);
    race.update(pad,1.0f/60); CHECK(detect(0x822C9050)==2 && word(detector.data()+88)==1);
    pad.buttons=0x4000; race.update(pad,1.0f/60); CHECK(detect(0x822CA518)==0 && word(result.data()+4)==0xC00000);
    pad.buttons=0; race.update(pad,1.0f/60); CHECK(detect(0x822CBD28)==1 && word(result.data()+4)==0x1400000);
    pad.buttons=0x2000; pad.ly=-32768; race.update(pad,1.0f/60);
    std::array<uint8_t,core::race_body_size> body{};
    race.write(body); CHECK(word(body.data()+740)==2 && word(body.data()+756)==2);
    CHECK(detect(0x822C9BF0)==1 && result[80]==100 && word(result.data()+4)==0x400100);
    CHECK(detect(0x822CB0B8)==1 && result[80]==100);
    pad.buttons=0x300; race.update(pad,1.0f/60); CHECK(detect(0x822CA810)==1 && word(result.data()+4)==0x180000);
    pad.buttons=0x8000; race.update(pad,1.0f/60); CHECK(detect(0x822CAC90)==2 && word(source.data()+104)==1);
    pad.buttons=0; pad.ry=32767; race.update(pad,1.0f/60);
    const auto hands=core::skeleton_frame(pad,1,0,0,true);
    CHECK(std::bit_cast<float>(word(hands.data()+48+32+7*16+4))>.85f);
    CHECK(std::bit_cast<float>(word(hands.data()+48+32+11*16+4))>.85f);
    CHECK(detect(0x822C8650)==1 && word(result.data()+20)==0x120);
    pad.ry=0; pad.rx=-32768; race.update(pad,1.0f/60);
    // Sideways past 0.45 reaches, on either detector; the game's filter then decides by player state whether it stays.
    result.fill(0); CHECK(detect(0x822C9E90)==1 && word(result.data()+4)==0x20000000 && word(result.data()+20)==0x20000);
    pad.rx=32767; race.update(pad,1.0f/60);
    result.fill(0); CHECK(detect(0x822CB340)==1 && word(result.data()+4)==0x40000000 && word(result.data()+20)==0x40000);
    pad.rx=int16_t(-(8689+0.40f*(32767-8689))); race.update(pad,1.0f/60);
    result.fill(0); CHECK(detect(0x822C9E90)==2 && word(result.data()+4)==0);
    // Up and sideways both hold: the skeleton raises the hands and reaches, as the results do.
    pad.rx=-32768; pad.ry=16000; race.update(pad,1.0f/60); result.fill(0); CHECK(detect(0x822C9E90)==1 && word(result.data()+4)==0x20000000);
    {
        const auto both=core::skeleton_frame(pad,1,0,0,true);
        CHECK(std::bit_cast<float>(word(both.data()+48+32+11*16+4))>.3f && std::bit_cast<float>(word(both.data()+48+32+7*16))<-0.65f);
        // Each stick position is its own pose, and the hands ease towards it.
        core::PadState half=pad; half.rx=0; half.ry=20000;
        const auto middle=core::skeleton_frame(half,1,0,0,true);
        const float y=std::bit_cast<float>(word(middle.data()+48+32+11*16+4));
        CHECK(y>.3f && y<.92f);
        core::RaceHands eased; core::PadState rest; rest.connected=true;
        CHECK(eased.update(rest,1000)[1][1]==.3f);
        rest.ry=32767; const float near=eased.update(rest,1016)[1][1]; CHECK(near>.3f && near<.85f);
        CHECK(eased.update(rest,3000)[1][1]>near);
        core::PadState reach; reach.connected=true; reach.rx=-32768;
        const auto reached=core::skeleton_frame(reach,1,0,0,true);
        // Sideways is level with the shoulder, and the other arm stays at rest.
        CHECK(std::bit_cast<float>(word(reached.data()+48+32+7*16))<-0.7f && std::fabs(std::bit_cast<float>(word(reached.data()+48+32+7*16+4))-.38f)<.01f);
        CHECK(std::bit_cast<float>(word(reached.data()+48+32+11*16))==.2f && std::bit_cast<float>(word(reached.data()+48+32+11*16+4))==.3f);
    }
    pad.ry=0; race.update(pad,1.0f/60);
    {
        // Menu hand: nothing until the stick moves; centre on the first push; X doubles the speed; BACK parks it.
        core::MenuHand hand; core::PadState menu; menu.connected=true;
        CHECK(!hand.update(menu,1000,false));
        menu.rx=32767; auto* at=hand.update(menu,1100,false);
        CHECK(at && (*at)[1]==0.2f && (*at)[0]>0.175f && core::right_stick_moved(menu));
        const float first=(*at)[0];
        at=hand.update(menu,1200,false); const float step=(*at)[0]-first;
        menu.buttons=0x4000; at=hand.update(menu,1300,false); CHECK((*at)[0]-first>step*2.9f);
        menu.buttons=0x20; CHECK(!hand.update(menu,1400,false));
        menu.buttons=0; menu.rx=0; CHECK(!hand.update(menu,1500,false));
        menu.ry=32767; at=hand.update(menu,1600,false); CHECK(at && (*at)[0]==0.175f);
        CHECK(!hand.update(menu,1700,true)); // A race ends it.
        const auto bytes=core::skeleton_frame(menu,1,0,0,false,false,at);
    }
    detector.fill(0);
    for (const auto [x,y]:{std::pair{32767,0},{0,32767},{-32767,0},{0,-32767}}) {
        pad.lx=int16_t(x); pad.ly=int16_t(y); race.update(pad,1.0f/60); CHECK(detect(0x822C9938)==1);
    }
    CHECK(std::fabs(std::bit_cast<float>(word(result.data()+56))-270)<.01f);
    pad.rt=255;
    for (unsigned i=1;i<=20;++i) { race.update(pad,1.0f/60); CHECK(detect(0x822CC8F0)==(i==20 ? 1 : 0)); }
    for (const auto [address,mask]:{std::pair{0x822CC2D0u,1u},{0x822CC590u,8u},{0x822CCD98u,16u},
            {0x822CD068u,2u},{0x822CDDB0u,0x400u}}) CHECK(detect(address)==1 && word(result.data()+20)==mask);
    pad.rx=32767; pad.ry=32767; race.update(pad,1.0f/60);
    std::array<uint8_t,96> wipe_detector=detector;
    CHECK(detect(0x822CDEE0)==0 && word(result.data()+20)==0x10000);
    CHECK(wipe_detector==detector); // The hand lives in the result set, where the game reads it.
    CHECK(int16_t(uint16_t(shared[4])<<8|shared[5])==14 && int16_t(uint16_t(shared[6])<<8|shared[7])==-14);
    for (unsigned i=0;i<60;++i) { result.fill(0); race.detect(0x822CDEE0,detector,result,source,shared); }
    CHECK(int16_t(uint16_t(shared[4])<<8|shared[5])==640 && int16_t(uint16_t(shared[6])<<8|shared[7])==-360);
    pad.rx=0; pad.ry=0; race.update(pad,1.0f/60);
    pad.lx=32767; race.update(pad,1.0f/60);
    CHECK(detect(0x822CD638)==1 && result[82]==100);
    CHECK(detect(0x822CD960)==1 && result[83]==100);
    CHECK(detect(0x822CD3F0)==0 && result[81]==100 && word(result.data()+20)==0x800);
    pad.buttons=0; race.update(pad,1.0f/60); CHECK(detect(0x822CE118)==0);
    pad.buttons=0x4000; race.update(pad,1.0f/60);
    CHECK(detect(0x822CE118)==1 && word(result.data()+20)==0x80); // At once when X goes down.
    std::vector<unsigned> strokes;
    for (unsigned i=1;i<=600;++i) { race.update(pad,1.0f/60); if (detect(0x822CE118)==1) { CHECK(word(result.data()+20)==0x80); strokes.push_back(i); } }
    CHECK(strokes.size()>=10 && strokes[0]>60 && strokes[0]<90); // The next stroke comes later than the first...
    CHECK(strokes[strokes.size()-1]-strokes[strokes.size()-2]<strokes[1]-strokes[0]); // ...and they speed up while held.
    pad={}; race.update(pad,1.0f/60); CHECK(detect(0x822C9050)==2);
}
static void full_race_route(const char* path) {
    std::ifstream file(path); CHECK(bool(file));
    const auto route=core::parse_input_script(file);
    std::vector<std::string> expected;
    for (const auto& event:route.sections[0]) if (!event.word.empty()) expected.push_back(event.word);
    CHECK(std::find(expected.begin(),expected.end(),"dolphinresort")!=expected.end());
    CHECK(route.sections[1].size()==2 && route.sections[1][0].tick==0);
    CHECK(route.sections[1][0].pad.ly==32767 && route.sections[1][1].pad.ly==0);
    CHECK(route.sections[1][1].tick==36000000);
    for (unsigned rate:{1u,2u,3u,4u}) {
        core::InputSampler sampler(route);
        sampler.anchor(core::InputAnchor::menu_ready,0);
        const uint64_t start=route.sections[0].back().tick+1000;
        std::vector<std::string> words;
        for (uint64_t update=0,tick=0;tick<start;tick=++update*1000/rate) {
            auto word=sampler.sample(tick); if (!word.empty()) words.push_back(std::move(word));
        }
        CHECK(words==expected);
        sampler.anchor(core::InputAnchor::race_begin,start);
        for (uint64_t update=0,tick=0;tick<=route.sections[1][1].tick;tick=++update*1000/rate) {
            CHECK(sampler.sample(start+tick).empty());
            CHECK(sampler.poll(0).state.ly==(tick<route.sections[1][1].tick ? 32767 : 0));
        }
    }
}
int main(int argc,char** argv) try {
    if(argc==3 && std::string_view(argv[1])=="--bindings-config") {
        auto expected=core::default_bindings(0);core::read_keys(argv[2],expected);
        CHECK(core::player1_keys().bindings.key==expected.key);return 0;
    }
    _putenv_s("CORE_ARM_REACH","pose"); // These tests cover the skeleton's poses and the detectors; flags are off then.
    CHECK(argc==4 || argc==5);
    if (argc==5) full_race_route(argv[4]);
    bindings();live_mapping(); live_race_gestures(); hud_toggle(); scene_hold(); relay_swap(); second_player(); tag_hands();
    std::ifstream route(argv[2]); CHECK(bool(route));
    const auto candidate=core::parse_input_script(route);
    CHECK(candidate.sections[0].size()==20 && candidate.sections[1].size()==2);
    CHECK(candidate.sections[0][5].pad.buttons==0x2000 && candidate.sections[0][6].pad.buttons==0);
    CHECK(candidate.sections[0].back().word=="ok");
    core::InputSampler race_route(candidate);
    race_route.anchor(core::InputAnchor::race_begin,0);
    race_route.sample(0); CHECK(race_route.poll(0).state.ly==32767);
    race_route.sample(3600000); CHECK(race_route.poll(0).state.ly==32767);
    race_route.sample(3660000); CHECK(race_route.poll(0).state.ly==0);
    std::ifstream gp_route(argv[3]); CHECK(bool(gp_route));
    const auto grand_prix=core::parse_input_script(gp_route);
    CHECK(grand_prix.sections[0].size()==15 && grand_prix.sections[1].size()==2);
    for (size_t i=0;i<8;++i) {
        const auto& gp=grand_prix.sections[0][i];
        const auto& solo=candidate.sections[0][i];
        CHECK(gp.tick==solo.tick && gp.player==solo.player && gp.pad==solo.pad && gp.word==solo.word);
    }
    CHECK(grand_prix.sections[0][8].tick==3007500 && grand_prix.sections[0][8].word=="ok");
    CHECK(grand_prix.sections[0][9].tick==3607500 && grand_prix.sections[0][9].pad.buttons==0x10);
    CHECK(grand_prix.sections[0][10].tick==3619500 && grand_prix.sections[0][10].pad.buttons==0);
    CHECK(grand_prix.sections[0][11].tick==4207500 && grand_prix.sections[0][11].word=="ok");
    CHECK(grand_prix.sections[0][12].tick==4807500 && grand_prix.sections[0][12].word=="ok");
    CHECK(grand_prix.sections[0][13].tick==5407500 && grand_prix.sections[0][13].pad.buttons==0x10);
    CHECK(grand_prix.sections[0][14].tick==5419500 && grand_prix.sections[0][14].pad.buttons==0);
    core::InputSampler gp_sampler(grand_prix);
    gp_sampler.anchor(core::InputAnchor::menu_ready,0);
    for (const auto& event:grand_prix.sections[0]) CHECK(gp_sampler.sample(event.tick)==event.word);
    CHECK(gp_sampler.sample(9607500).empty() && gp_sampler.poll(0).state.ly==0);
    CHECK(grand_prix.sections[1][0].tick==0 && grand_prix.sections[1][1].tick==3660000);
    gp_sampler.anchor(core::InputAnchor::race_begin,9607500);
    gp_sampler.sample(9607500); CHECK(gp_sampler.poll(0).state.ly==32767);
    gp_sampler.sample(13207500); CHECK(gp_sampler.poll(0).state.ly==32767);
    gp_sampler.sample(13267500); CHECK(gp_sampler.poll(0).state.ly==0);
    const std::string header="CORE_INPUT_SCRIPT 1 60000\n[menu_ready]\n";
    rejected("CORE_INPUT_SCRIPT 2 60000\n",1);
    rejected("CORE_INPUT_SCRIPT 1 60\n",1);
    rejected("",1);
    for (const auto* event:{"0 pad 4 1 0 0 0 0 0 0 0","0 pad 0 2 0 0 0 0 0 0 0",
        "0 pad 0 1 0x400 0 0 0 0 0 0","0 pad 0 1 0 256 0 0 0 0 0",
        "0 pad 0 1 0 0 0 -32769 0 0 0","0 pad 0 1 0 0 0 32768 0 0 0",
        "0 pad 0 0 1 0 0 0 0 0 0","-1 say ok","18446744073709551616 say ok",
        "0 say ok extra","0 press A","0 pad 0 1 0 0 0 0 0 0 0 extra","0 say 12345678901234567890123456789012"}) rejected(header+event,3);
    rejected(header+"1000 say ok\n0 say start",4);
    rejected(header+"0 say ok\n0 say start",4);
    rejected(header+"0 pad 0 1 0 0 0 0 0 0 0\n0 pad 0 1 1 0 0 0 0 0 0",4);
    rejected(header+"0 pad 0 1 1 0 0 0 0 0 0\n999 pad 0 1 0 0 0 0 0 0 0",4);
    rejected(header+"[menu_ready]",3);
    rejected(header+"[unknown]",3);
    CHECK(parse(header+"18446744073709551615 say ok").sections[0][0].tick==UINT64_MAX);
    std::ifstream fixture(argv[1]); CHECK(bool(fixture));
    core::InputSampler sampler(core::parse_input_script(fixture));
    CHECK(sampler.poll(0).state.connected && !sampler.poll(3).state.connected);
    CHECK(sampler.sample(9000).empty());
    sampler.anchor(core::InputAnchor::menu_ready,10000);
    CHECK(sampler.sample(10000)=="start");
    CHECK(sampler.poll(1).packet==1 && sampler.poll(1).state.lx==-32768);
    CHECK(sampler.poll(2).state.buttons==0xF3FF && sampler.poll(3).state.connected);
    CHECK(sampler.sample(10000).empty());
    CHECK(sampler.poll(1).packet==1);
    CHECK(sampler.sample(11000).empty() && sampler.poll(1).packet==2 && !sampler.poll(1).state.connected);
    CHECK(sampler.sample(12000).empty() && sampler.poll(0).state.rt==255);
    CHECK(sampler.sample(13000)=="ok");
    sampler.anchor(core::InputAnchor::menu_ready,13000);
    CHECK(sampler.sample(14000).empty());
    sampler.anchor(core::InputAnchor::race_begin,20000);
    CHECK(sampler.sample(20000).empty() && sampler.poll(0).state.rt==0);
    sampler.anchor(core::InputAnchor::race_begin,30000);
    CHECK(sampler.sample(3620000).empty() && sampler.poll(0).state.lx==32767);
    CHECK(sampler.sample(5000000).empty() && sampler.poll(0).state.lx==32767);
    bool backwards=false;
    try { sampler.sample(1); } catch (const std::runtime_error&) { backwards=true; } CHECK(backwards);
    core::InputSampler skipped(parse(header+"0 pad 0 1 1 0 0 0 0 0 0\n1000 pad 0 1 0 0 0 0 0 0 0"));
    skipped.anchor(core::InputAnchor::menu_ready,0);
    bool lost=false; try { skipped.sample(2000); } catch (const std::runtime_error&) { lost=true; } CHECK(lost);
    CHECK(skipped.poll(0).packet==0);
    core::InputSampler fast(parse(header+"0 pad 0 1 1 0 0 0 0 0 0\n1000 pad 0 1 0 0 0 0 0 0 0"));
    fast.anchor(core::InputAnchor::menu_ready,0);
    fast.sample(0); fast.sample(500); CHECK(fast.poll(0).packet==1); fast.sample(1000); CHECK(fast.poll(0).packet==2);
    std::thread poller([&] { for (int i=0;i<10000;++i) CHECK(fast.poll(0).packet==2); });
    for (uint64_t tick=1500;tick<10000;tick+=500) fast.sample(tick);
    poller.join();
    core::PadState pad; pad.connected=true;
    auto skeleton=core::skeleton_frame(pad,7,1000,0xFFFFFFFE,false);
    CHECK(word(skeleton.data()+4)==1000 && word(skeleton.data()+8)==7);
    CHECK(word(skeleton.data()+48)==2 && word(skeleton.data()+52)==1 && word(skeleton.data()+56)==0xFFFFFFFE);
    CHECK(word(skeleton.data()+48+448)==0);
    CHECK(std::bit_cast<float>(word(skeleton.data()+48+32+3*16+4))==0.62f);
    CHECK(std::bit_cast<float>(word(skeleton.data()+48+32+11*16))==-0.046f);
    CHECK(std::bit_cast<float>(word(skeleton.data()+48+32+11*16+4))==0.526f);
    CHECK(std::bit_cast<float>(word(skeleton.data()+48+32+11*16+8))==2.25f);
    skeleton=core::skeleton_frame(pad,8,60000,0,true);
    CHECK(std::bit_cast<float>(word(skeleton.data()+48+32+11*16+4))==.3f);
    pad.ry=32767; skeleton=core::skeleton_frame(pad,8,61000,0,true);
    CHECK(std::bit_cast<float>(word(skeleton.data()+48+32+11*16+4))>.85f);
    pad={}; skeleton=core::skeleton_frame(pad,9,62000,0,false); CHECK(word(skeleton.data()+48)==0);
    core::RaceInput body;
    std::array<uint8_t,core::race_body_size> bytes{};
    pad.connected=true; pad.lx=32767; pad.rt=255;
    body.update(pad,1.0f/60); body.write(bytes);
    CHECK(std::bit_cast<float>(word(bytes.data()+640))==4.5f);
    CHECK(std::bit_cast<float>(word(bytes.data()+644))==1);
    CHECK(std::bit_cast<float>(word(bytes.data()+92))==1);
    pad.buttons=0x1000; body.update(pad,1.0f/60); pad.buttons=0; body.update(pad,1.0f/60); body.write(bytes);
    CHECK(std::bit_cast<float>(word(bytes.data()+36))==1);
    pad={}; body.update(pad,1.0f/60); body.write(bytes); CHECK(word(bytes.data()+36)==0 && word(bytes.data()+32)==0);
    CHECK(std::string(core::pad_speech(0x10,false))=="start" && std::string(core::pad_speech(0x10,true))=="pauseopen");
    CHECK(core::dialog_choice(0x1000,4)==0 && core::dialog_choice(0x4000,4)==0);
    CHECK(core::dialog_choice(0x2000,4)==1 && core::dialog_choice(0x3000,4)==0);
    CHECK(core::dialog_choice(0x1000,3)==2 && core::dialog_choice(0x4000,3)==2);
    CHECK(core::dialog_choice(0x2000,3)==-1 && core::dialog_choice(0,4)==-1);
    CHECK(core::dialog_choice(0x1000,2)==-1);
    core::RaceGameplayProgress progress;
    core::GameplayObservation observation;
    observation.object=1; observation.controller=2; observation.supported=true; observation.phase=9;
    progress.constructed(1); progress.observe(observation);
    for (unsigned i=1;i<=300;++i) {
        observation.phase=i==300 ? 11 : 10; observation.countdown_ms=5000-i*(1000.0/60);
        progress.observe(observation);
    }
    CHECK(progress.snapshot(1).countdown_tick==300 && progress.snapshot(1).race_tick==0);
    for (unsigned i=1;i<=3601;++i) { observation.elapsed_ms=i*(1000.0/60); progress.observe(observation); }
    CHECK(progress.snapshot(1).race_tick==3601 && progress.snapshot(1).state==core::GameplayState::advancing);
    observation.paused=true; progress.observe(observation); CHECK(progress.snapshot(1).state==core::GameplayState::paused);
    observation.paused=false; observation.elapsed_ms+=40; progress.observe(observation);
    CHECK(progress.snapshot(1).state==core::GameplayState::invalid);
    CHECK(progress.snapshot(3).state==core::GameplayState::outside);
    std::cout<<"input parser / sampler / skeleton / body / race clock passed\n";
} catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
