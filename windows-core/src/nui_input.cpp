// SPDX-License-Identifier: GPL-3.0-or-later
// Ported from Free-Riders-Recompiled fcf9b77 nui_skeleton.cpp, nui_race.cpp
// and nui_speech.cpp (GPL-3.0). Solo input; menu/race detector additions are live-only.
#include "nui_input.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <string_view>
#include <cstdlib>
#include <cstdio>
#include <cassert>

namespace core {
static void word(uint8_t* bytes, uint32_t value) {
    for (unsigned i=0;i<4;++i) bytes[i]=uint8_t(value>>((3-i)*8));
}
static void number(uint8_t* bytes, float value) { word(bytes,std::bit_cast<uint32_t>(value)); }
static float axis(int16_t value, int dead=7849) {
    const float v=float(value);
    return std::fabs(v)<=dead ? 0 : std::clamp((v-std::copysign(float(dead),v))/(32767-dead),-1.0f,1.0f);
}
// The right stick's reach threshold and dead zone, shared by the skeleton and the gesture results.
constexpr float reach_threshold=0.45f;
constexpr int right_dead=8689;
// The stick is the direction the arm points, around the shoulder: at rest it hangs, up is overhead and sideways is level
// with the shoulder. Left of centre moves only the left arm, right only the right one, up and down both.
static std::array<float,3> arm_rest(float side) {
    // The right hand rests in front of the chest, which leaves the riding pose as the game draws it. CORE_ARM_REST "x,y,z" overrides it.
    static const std::array<float,3> right=[] {
        std::array<float,3> at{0.20f,0.30f,2.20f};
        if (const char* v=std::getenv("CORE_ARM_REST")) std::sscanf(v,"%f,%f,%f",&at[0],&at[1],&at[2]);
        return at;
    }();
    return side>0 ? right : std::array<float,3>{-0.25f,-0.15f,2.45f};
}
static std::array<float,3> arm_hand(float side, float x, float y) {
    const std::array<float,3> shoulder{side*0.18f,0.38f,2.5f}, rest=arm_rest(side);
    const float amount=std::min(std::sqrt(x*x+y*y),1.0f);
    if (amount==0) return rest;
    const std::array<float,3> from{rest[0]-shoulder[0],rest[1]-shoulder[1],rest[2]-shoulder[2]};
    const float span=std::sqrt(from[0]*from[0]+from[1]*from[1]+from[2]*from[2]), scale=amount/std::sqrt(x*x+y*y);
    // Raising through the middle goes forward (towards the sensor) rather than through the shoulder.
    std::array<float,3> arm{(1-amount)*from[0]/span+x*scale,(1-amount)*from[1]/span+y*scale,(1-amount)*from[2]/span-amount*(1-amount)};
    const float size=std::sqrt(arm[0]*arm[0]+arm[1]*arm[1]+arm[2]*arm[2]), length=std::lerp(span,0.54f,amount);
    for (unsigned i=0;i<3;++i) arm[i]=shoulder[i]+arm[i]/size*length;
    return arm;
}
// CORE_ARM_REACH. gated (default): reach goes through the detectors and the game's filter by player state, as with a Kinect; the
// skeleton's hands stay still and the riding pose plays the reach where the game allows it. pose: the same, with the stick posing
// the skeleton's arms. flags: the No Kinect Patch's behaviour (measured in Xenia), the reach flags on the published result on any road.
static std::string_view reach_mode() { static const std::string_view mode=[] { const char* v=std::getenv("CORE_ARM_REACH"); return std::string_view(v ? v : "gated"); }(); return mode; }
uint32_t RaceInput::reach_flags() const {
    if (reach_mode()!="flags" || !pad_.connected) return 0;
    const float rx=axis(pad_.rx,right_dead);
    return std::fabs(rx)<=reach_threshold ? 0 : rx<0 ? 0xA0000000u : 0xC0000000u;
}
static std::array<std::array<float,3>,2> race_hand_targets(const PadState& pad) {
    if (reach_mode()!="pose") return {arm_rest(-1),arm_rest(1)};
    const float rx=axis(pad.rx,right_dead), ry=axis(pad.ry,right_dead);
    return {arm_hand(-1,std::min(rx,0.0f),ry),arm_hand(1,std::max(rx,0.0f),ry)};
}
const std::array<std::array<float,3>,2>& RaceHands::update(const PadState& pad, uint64_t ms) {
    const auto target=race_hand_targets(pad);
    const float seconds=started_ && ms>last_ms_ ? std::min(float(ms-last_ms_)/1000.0f,0.1f) : 0.0f;
    const float blend=started_ ? 1.0f-std::exp(-seconds/0.06f) : 1.0f;
    for (unsigned side=0;side<2;++side) for (unsigned i=0;i<3;++i) hands_[side][i]+=(target[side][i]-hands_[side][i])*blend;
    last_ms_=ms; started_=true;
    return hands_;
}
static void skeleton_body(uint8_t* body, const PadState& pad, uint32_t slot, uint32_t tracking_id, uint32_t enrollment, bool racing, bool scene_cursor, const std::array<float,3>* menu_hand, const std::array<std::array<float,3>,2>* race_hands) {
    if (!pad.connected) return;
    using Vector=std::array<float,3>;
    std::array<Vector,20> joints{};
    joints[0]={0,-0.05f,2.5f}; joints[1]={0,0.1f,2.5f};
    joints[2]={0,0.42f,2.5f}; joints[3]={0,0.62f,2.5f};
    joints[4]={-0.18f,0.38f,2.5f}; joints[8]={0.18f,0.38f,2.5f};
    Vector left{-0.25f,-0.15f,2.45f}, right{0.25f,-0.15f,2.45f};
    // Upstream parked_hand: raised above the shoulder, near screen (60,50), clear of buttons.
    if (!racing) right=menu_hand ? *menu_hand : scene_cursor ? Vector{0.175f,0.2f,2.25f} : Vector{-0.046f,0.526f,2.25f};
    else {
        const auto hands=race_hands ? *race_hands : race_hand_targets(pad);
        left=hands[0]; right=hands[1];
    }
    for (unsigned side=0;side<2;++side) {
        const unsigned shoulder=side ? 8 : 4;
        const auto& hand=side ? right : left;
        for (unsigned j=0;j<3;++j) {
            joints[shoulder+1][j]=joints[shoulder][j]+(hand[j]-joints[shoulder][j])*0.5f;
            joints[shoulder+2][j]=joints[shoulder][j]+(hand[j]-joints[shoulder][j])*0.92f;
        }
        joints[shoulder+1][1]-=0.05f; joints[shoulder+3]=hand;
        const unsigned hip=side ? 16 : 12;
        const float sign=side ? 1.0f : -1.0f;
        joints[hip]={sign*0.1f,-0.1f,2.5f}; joints[hip+1]={sign*0.11f,-0.52f,2.5f};
        joints[hip+2]={sign*0.12f,-0.92f,2.5f}; joints[hip+3]={sign*0.12f,-0.97f,2.42f};
    }
    word(body,2); word(body+4,tracking_id); word(body+8,enrollment); word(body+12,slot);
    const auto vector=[&](unsigned at,const Vector& v) {
        for (unsigned i=0;i<3;++i) number(body+at+i*4,v[i]);
        number(body+at+12,1);
    };
    vector(16,joints[0]);
    // In a race, unless the stick poses them, the arms send nothing: the riding pose is then the game's own (measured in the No Kinect Patch).
    const bool no_arms=racing && reach_mode()!="pose";
    for (unsigned i=0;i<20;++i) {
        if (no_arms && i>=4 && i<12) continue;
        vector(32+16*i,joints[i]); word(body+352+4*i,2);
    }
}
std::array<uint8_t,skeleton_size> skeleton_frame(const PadState& pad, uint32_t frame, uint64_t ms, uint32_t enrollment, bool racing, bool scene_cursor, const std::array<float,3>* menu_hand, const std::array<std::array<float,3>,2>* race_hands, uint32_t tracking_id) {
    std::array<uint8_t,skeleton_size> bytes{};
    word(bytes.data(),uint32_t(ms>>32)); word(bytes.data()+4,uint32_t(ms)); word(bytes.data()+8,frame);
    number(bytes.data()+20,1); number(bytes.data()+28,1); number(bytes.data()+36,1);
    skeleton_body(bytes.data()+48,pad,0,tracking_id,enrollment,racing,scene_cursor,menu_hand,race_hands);
    return bytes;
}
void skeleton_second_slot(std::array<uint8_t,skeleton_size>& bytes, const PadState& pad, uint32_t enrollment, bool racing, const std::array<float,3>* menu_hand, const std::array<std::array<float,3>,2>* race_hands) {
    skeleton_body(bytes.data()+48+448,pad,1,2,enrollment,racing,false,menu_hand,race_hands);
}
bool right_stick_moved(const PadState& pad) { return pad.connected && (axis(pad.rx,right_dead)!=0 || axis(pad.ry,right_dead)!=0); }
const std::array<float,3>* MenuHand::update(const PadState& pad, uint64_t ms, bool racing) {
    const float seconds=last_ms_ && ms>last_ms_ ? std::min(float(ms-last_ms_)/1000.0f,0.1f) : 0.0f;
    last_ms_=ms;
    if (racing || !pad.connected || (pad.buttons&0x20)) { active_=false; return nullptr; }
    const float rx=axis(pad.rx,right_dead), ry=axis(pad.ry,right_dead);
    if (!active_) {
        if (rx==0 && ry==0) return nullptr;
        active_=true; hand_={0.175f,0.2f,2.25f};
    }
    const float speed=(pad.buttons&0x4000) ? 2.0f : 1.0f;
    hand_[0]=std::clamp(hand_[0]+rx*0.35f*seconds*speed,-0.4f,0.7f);
    hand_[1]=std::clamp(hand_[1]+ry*seconds*speed,-0.3f,0.7f);
    return &hand_;
}
void RaceInput::update(const PadState& pad, float seconds, unsigned rate) {
    assert(rate && rate<=UINT32_MAX/20);
    if (rate!=rate_) {
        crouch_ticks_=uint32_t(uint64_t(crouch_ticks_)*rate/rate_);
        trigger_ticks_=uint32_t(uint64_t(trigger_ticks_)*rate/rate_);
        rate_=rate; wipe_steps_={};
    }
    const uint16_t previous=pad_.buttons;
    pad_=pad;
    // Disconnection is neutral, not a synthetic release/jump.
    pressed_=pad.connected ? pad.buttons&~previous : 0;
    released_=pad.connected ? previous&~pad.buttons : 0;
    held_seconds_=(pad.buttons&0x4000) ? held_seconds_+seconds : 0;
    crouch_ticks_=pad.connected && (pad.buttons&0x1000) ? std::min(crouch_ticks_+1,6u*rate_) : 0;
    trigger_ticks_=pad.connected && pad.rt>30 ? trigger_ticks_%(20*rate_)+1 : 0;
    if (!pad.connected || pad.rt<=30) wipe_steps_={};
}
void RaceInput::write(std::array<uint8_t,race_body_size>& bytes) const {
    const auto f=[&](unsigned at,float v) { number(bytes.data()+at,v); };
    const auto u=[&](unsigned at,uint32_t v) { word(bytes.data()+at,v); };
    const float lx=axis(pad_.lx), ly=axis(pad_.ly);
    f(0,held_seconds_); f(4,(released_&0x1000)!=0); f(8,(pad_.buttons&0x1000)!=0);
    f(16,axis(pad_.rx,8689)); f(32,0.0f-lx); f(36,(released_&0x1000)!=0); f(40,ly);
    f(48,(pressed_&0x4000)!=0); f(52,(released_&0x4000)!=0); f(72,(pressed_&0x8000)!=0);
    f(88,lx); f(92,pad_.rt>30); f(96,axis(pad_.ry,8689));
    u(256,pad_.lt>30); u(260,(pressed_&0x100)!=0); u(264,(pressed_&0x200)!=0);
    u(268,(pad_.buttons&0x2000)!=0); u(272,(pad_.buttons&0x2000)!=0);
    f(640,1+3.5f*std::max(lx,0.0f)); f(644,1+3.5f*std::max(-lx,0.0f));
    const uint32_t hands=(ly<=-0.75f || (pad_.buttons&0x3000)) ? 2 : 0;
    u(740,hands); u(756,hands);
}
const char* pad_speech(uint16_t pressed, bool racing) {
    if (pressed&0x10) return racing ? "pauseopen" : "start";
    if (pressed&0x1000) return "ok";
    if (pressed&0x2000) return "back";
    if (pressed&0x4000) return "next";
    if (pressed&1) return "up";
    if (pressed&2) return "down";
    return "";
}
int dialog_choice(uint16_t pressed, uint32_t layout, bool live) {
    const bool confirm=pressed&(live ? 0x1000 : (0x1000|0x4000));
    if (layout==4) {
        if (confirm) return 0;
        if (pressed&0x2000) return 1;
    }
    if (layout==3 && confirm) return 2;
    return -1;
}
bool SceneSkipHold::update(const PadState& pad, bool racing, uint64_t input_update) {
    const bool held=pad.connected && ((pad.buttons&0x10) || ((pad.buttons&0x4000) && !right_stick_moved(pad)));
    if (racing || input_update-last_>2) armed_=false;
    last_=input_update;
    if (!held) armed_=!racing;
    return held && armed_;
}
RelaySwap::Event RelaySwap::update(uint16_t pressed, bool relay, bool racing, uint32_t racer_state, bool menu_asks) {
    if (!relay) {
        armed_=false; last_state_=~0u;
        out_.store(0,std::memory_order_relaxed);
        return tracking_.exchange(1,std::memory_order_relaxed)!=1 ? Event::left : Event::none;
    }
    Event event=Event::none;
    if (racer_state!=last_state_) {
        if (racing && racer_state==3 && last_state_==5) { armed_=true; event=Event::gate; }
        last_state_=racer_state;
    }
    if (racer_state!=3) armed_=false;
    if (out_.load(std::memory_order_relaxed) || !(pressed&(0x1000|0x20)) || !((racing && armed_) || menu_asks)) return event;
    armed_=false;
    out_.store(45,std::memory_order_relaxed);
    return Event::swap;
}
RelaySwap::Frame RelaySwap::frame() {
    const uint32_t out=out_.load(std::memory_order_relaxed);
    if (!out) return {true,tracking_.load(std::memory_order_relaxed),false};
    uint32_t tracking=tracking_.load(std::memory_order_relaxed);
    if (out==1) { tracking=std::max(tracking+1,3u); tracking_.store(tracking,std::memory_order_relaxed); }
    out_.store(out-1,std::memory_order_relaxed);
    return {false,tracking,out==1};
}
void TwoPlayerRace::update(bool second, bool racing, bool relay) {
    if (!racing) { active_.store(false,std::memory_order_relaxed); armed_=second; return; }
    if (armed_ && second && !relay) active_.store(true,std::memory_order_relaxed);
    armed_=false;
}
void HudToggle::restart() {
    wanted_.store(false,std::memory_order_relaxed); restart_.store(true,std::memory_order_relaxed);
}
bool HudToggle::update(uint16_t pressed, int16_t ly, uint32_t race, bool menu) {
    if (race!=race_) { race_=race; restart(); }
    // The keyboard's Up arrow is also the stick pushed forward: only a D-pad press on its own is the toggle.
    if (!race || menu || !(pressed&1) || ly>16384) return false;
    wanted_.store(!wanted_.load(std::memory_order_relaxed),std::memory_order_relaxed);
    return true;
}
void HudToggle::forget() {
    if (restart_.exchange(false,std::memory_order_relaxed)) { applied_=false; shown_=true; }
}
bool HudToggle::game_call(uint32_t mode) {
    forget();
    shown_=mode==0;
    return applied_ && mode==0;
}
int HudToggle::sync() {
    forget();
    const bool wanted=wanted_.load(std::memory_order_relaxed);
    if (wanted==applied_) return -1;
    applied_=wanted;
    return shown_ ? int(wanted) : -1;
}
uint16_t MenuPad::update(const PadState& pad, bool menu, unsigned rate) {
    assert(rate && rate<=(UINT32_MAX-1)/24);
    if (rate!=rate_) {
        for (auto& held:held_) if (held) held=unsigned(uint64_t(held-1)*rate/rate_)+1;
        rate_=rate;
    }
    uint16_t buttons=pad.connected ? pad.buttons : 0;
    if (pad.connected && menu) {
        if (pad.lx < -16384) buttons|=4;
        if (pad.lx > 16384) buttons|=8;
        if (pad.ly < -16384) buttons|=2;
        if (pad.ly > 16384) buttons|=1;
    }
    if ((buttons&3)==3) buttons&=uint16_t(~3);
    if ((buttons&12)==12) buttons&=uint16_t(~12);
    uint16_t edges=buttons&~previous_;
    previous_=buttons;
    for (unsigned i=0;i<4;++i) {
        if (!menu || !(buttons&(1u<<i))) held_[i]=0;
        else if (++held_[i]>=1+24*rate && (held_[i]-1-24*rate)%(6*rate)==0) edges|=uint16_t(1u<<i);
    }
    return edges;
}
int ring_step(uint16_t pressed) {
    const bool left=pressed&4, right=pressed&8;
    return left==right ? 0 : (left ? -1 : 1);
}
uint32_t menu_shortcut_command(uint32_t type) {
    switch (type) { case 33: return 15; case 34: return 16; case 35: return 49; default: return 0; }
}
bool MenuProgress::update(uint32_t manager, MenuAction before, MenuAction after, bool serviced, unsigned rate) {
    assert(rate && rate<=UINT32_MAX/30);
    if (rate!=rate_) { stalled_=unsigned(uint64_t(stalled_)*rate/rate_); rate_=rate; }
    if (manager_!=manager || previous_.type!=after.type || previous_.command!=after.command) stalled_=0;
    manager_=manager; previous_=after;
    if (!after.type || serviced || before!=after) { stalled_=0; return false; }
    if (stalled_<30*rate) ++stalled_;
    return stalled_>=30*rate;
}

uint32_t RaceInput::detect(uint32_t address, std::array<uint8_t,96>& detector,
        std::array<uint8_t,84>& result, std::array<uint8_t,108>& source, std::array<uint8_t,8>& shared) const {
    const auto read=[](const uint8_t* p) { return uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3]; };
    const auto bits=[&](unsigned at,uint32_t mask) { word(result.data()+at,read(result.data()+at)|mask); };
    const auto primary=[&](uint32_t mask) { bits(4,mask); return 1u; };
    const bool a=pad_.connected && (pad_.buttons&0x1000), b=pad_.connected && (pad_.buttons&0x2000);
    const float lx=axis(pad_.lx), ly=axis(pad_.ly), rx=axis(pad_.rx,8689), ry=axis(pad_.ry,8689);
    const bool trigger=pad_.connected && pad_.rt>30;
    switch (address) {
    case 0x822C9050: {
        const bool jump=(released_&0x1000)!=0;
        word(detector.data()+88,jump ? ~0u : 1); word(detector.data()+92,jump ? ~0u : 1);
        return jump ? primary(0x200) : 2;
    }
    case 0x822C8778: return !a ? 2 : (crouch_ticks_>=6*rate_ ? primary(0x7000) : 0);
    case 0x822CB840: return a ? primary(0x7000) : 0;
    case 0x822C8650:
        if (ry<=0) return 2;
        bits(20,0x120); return primary(0x100000C0);
    case 0x822C9E90: case 0x822CB340:
        if (reach_mode()=="flags" || std::fabs(rx)<=reach_threshold) return 2;
        bits(20,rx<0 ? 0x20000 : 0x40000); return primary(rx<0 ? 0x20000000 : 0x40000000);
    case 0x822C9180: return a ? primary(0x40000) : 2;
    case 0x822CA6B0:
        if (b) return primary(0x400000);
        bits(20,0x2000); return 2;
    case 0x822C9BF0: case 0x822CB0B8:
        result[80]=b ? (address==0x822CB0B8 ? 100 : uint8_t(std::fabs(ly)*100)) : 0;
        return b ? primary(address==0x822CB0B8 ? 0x100 : 0x400100) : 2;
    case 0x822CA518: case 0x822CBD28:
        if (pressed_&0x4000) { bits(4,0xC00000); return 0; }
        return released_&0x4000 ? primary(0x1400000) : 2;
    case 0x822CA810: case 0x822CBF30: {
        const uint32_t mask=((pressed_&0x100) ? 0x80000 : 0)|((pressed_&0x200) ? 0x100000 : 0);
        return mask ? primary(mask) : 0;
    }
    case 0x822CAC90: {
        if (!(pressed_&0x8000)) return 0;
        const uint32_t goofy=read(result.data()+72)==0;
        word(result.data()+72,goofy); word(source.data()+104,goofy);
        word(source.data()+100,goofy ? 0x8218B518 : 0x8218B4F8);
        word(source.data()+96,goofy ? 0x8218B4F8 : 0x8218B518);
        bits(4,0x200000); return 2;
    }
    case 0x822C9938: {
        const bool turning=lx*lx+ly*ly>=.25f;
        float total=std::bit_cast<float>(read(detector.data()+72));
        if (turning) {
            const float angle=std::atan2(ly,lx)*57.29578f;
            if (detector[80]) {
                float delta=angle-std::bit_cast<float>(read(detector.data()+76));
                if (delta>180) delta-=360; else if (delta < -180) delta+=360;
                total+=delta; number(detector.data()+72,total);
            }
            number(detector.data()+76,angle);
        }
        detector[80]=turning; number(result.data()+56,total); return primary(0x800);
    }
    case 0x822CC2D0: if (trigger) { bits(20,1); return 1; } return 0;
    case 0x822CC590:
        if (!trigger) return 0;
        detector[72]=255; word(detector.data()+76,1); bits(20,8); return 1;
    case 0x822CCD98:
        if (!trigger) return 0;
        word(detector.data()+76,1); bits(20,0x10); return 1;
    case 0x822CD068:
        if (!trigger) return 0;
        word(detector.data()+72,0); bits(20,2); return 1;
    case 0x822CDDB0:
        if (!trigger) return 0;
        detector[72]=255; bits(20,0x400); return 1;
    case 0x822CC8F0:
        if (!trigger) return 2;
        if (trigger_ticks_==20*rate_) { bits(20,0x44); return 1; } return 0;
    case 0x822CDEE0:
        if (trigger) {
            bits(20,0x10000);
            // The game keeps the wiping hand in the result set (+76 x, +78 y), in pixels from the centre of a 1280x720 view.
            for (unsigned at:{4u,6u}) {
                const auto old=int16_t(uint16_t(shared[at])<<8|shared[at+1]);
                const float limit=at==4 ? 640.0f : 360.0f;
                auto next=uint16_t(int16_t(std::clamp(float(old)+(at==4 ? rx : -ry)*14,-limit,limit)));
                if (rate_>1) {
                    const unsigned i=(at-4)/2;
                    // Quantize once per whole move: truncation changes on either side of zero.
                    if (!wipe_steps_[i] || old!=wipe_position_[i]) {
                        wipe_delta_[i]=int16_t(next)-old;
                        wipe_remainder_[i]=0; wipe_steps_[i]=rate_;
                    }
                    const int delta=wipe_remainder_[i]+wipe_delta_[i];
                    next=uint16_t(int16_t(std::clamp(old+delta/int(rate_),-int(limit),int(limit))));
                    wipe_remainder_[i]=delta%int(rate_); --wipe_steps_[i];
                    wipe_position_[i]=int16_t(next);
                }
                shared[at]=uint8_t(next>>8); shared[at+1]=uint8_t(next);
            }
        }
        return 0;
    case 0x822CD638: case 0x822CD960: {
        const unsigned at=address==0x822CD638 ? 82 : 83;
        if (lx!=0 || at==83) result[at]=uint8_t(int8_t(lx*100));
        if (lx!=0 && result[at]) { bits(20,at==82 ? 0x1000 : 0x4000); return 1; } return 0;
    }
    case 0x822CD3F0:
        result[81]=uint8_t(int8_t(lx*100)); if (result[81]) bits(20,0x800); return 0;
    case 0x822CE118: {
        // A stroke as X goes down, then faster the longer it is held. The meter is the detector's own +72 with the game's
        // 0.5 limit, so a stroke cannot be lost when the game does not run this detector on every frame.
        const bool x=pad_.connected && (pad_.buttons&0x4000);
        const float meter=std::bit_cast<float>(read(detector.data()+72));
        if (!x) { number(detector.data()+72,1); return 0; }
        const float increment=rate_==1 ? held_seconds_*0.01f : held_seconds_*0.01f/float(rate_);
        const float next=meter>0.5f ? meter : meter+increment;
        if (next<=0.5f) { number(detector.data()+72,next); return 0; }
        number(detector.data()+72,0); bits(20,0x80); return 1;
    }
    default: return 0;
    }
}
}
