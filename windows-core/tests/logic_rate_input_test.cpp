// SPDX-License-Identifier: GPL-3.0-or-later
#include "nui_input.h"
#include <bit>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <vector>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
static uint32_t word(const uint8_t* p) { return uint32_t(p[0])<<24|uint32_t(p[1])<<16|uint32_t(p[2])<<8|p[3]; }
static uint64_t input_bytes(unsigned rate=0) {
    core::RaceInput input;
    std::array<uint8_t,core::race_body_size> body{};
    std::array<uint8_t,96> detector{};
    std::array<uint8_t,84> result{};
    std::array<uint8_t,108> source{};
    std::array<uint8_t,8> shared{};
    uint64_t hash=14695981039346656037ull;
    const auto bytes=[&](const auto& data) { for (const auto byte:data) { hash^=byte; hash*=1099511628211ull; } };
    for (unsigned step=0;step<600;++step) {
        core::PadState pad;
        pad.connected=step%53!=0;
        pad.buttons=uint16_t((step/7*0x1021)&0xF3FF);
        pad.lx=int16_t(step*1193); pad.ly=int16_t(step*1723);
        pad.rx=int16_t(step*1777); pad.ry=int16_t(step*2347);
        pad.lt=uint8_t(step*37); pad.rt=uint8_t(step*71);
        if (rate) input.update(pad,(1.0f/60.0f)*(1.0f/float(rate)),rate); else input.update(pad,1.0f/60.0f);
        input.write(body); bytes(body);
        for (uint32_t address:{0x822C8650u,0x822C8778u,0x822C9050u,0x822C9180u,0x822C9938u,
                0x822C9BF0u,0x822C9E90u,0x822CA518u,0x822CA6B0u,0x822CA810u,0x822CAC90u,
                0x822CB0B8u,0x822CB340u,0x822CB840u,0x822CBD28u,0x822CBF30u,0x822CC2D0u,
                0x822CC590u,0x822CC8F0u,0x822CCD98u,0x822CD068u,0x822CD3F0u,0x822CD638u,
                0x822CD960u,0x822CDDB0u,0x822CDEE0u,0x822CE118u}) {
            result.fill(0);
            const uint32_t status=input.detect(address,detector,result,source,shared);
            bytes(std::bit_cast<std::array<uint8_t,4>>(status));
            bytes(detector); bytes(result); bytes(source); bytes(shared);
        }
    }
    return hash;
}
static void rate_input(unsigned rate) {
    core::RaceInput input;
    core::PadState pad; pad.connected=true;
    std::array<uint8_t,core::race_body_size> body{};
    std::array<uint8_t,96> detector{};
    std::array<uint8_t,84> result{};
    std::array<uint8_t,108> source{};
    std::array<uint8_t,8> shared{};
    const auto update=[&] { input.update(pad,(1.0f/60.0f)*(1.0f/float(rate)),rate); };
    const auto detect=[&](uint32_t address) { result.fill(0); return input.detect(address,detector,result,source,shared); };
    pad.buttons=0x5000; pad.rt=255;
    for (unsigned step=1;step<=40*rate;++step) {
        update(); input.write(body);
        CHECK(detect(0x822C8778)==(step>=6*rate ? 1u : 0u));
        CHECK(detect(0x822CC8F0)==(step%(20*rate)==0 ? 1u : 0u));
        CHECK(word(body.data()+48)==(step==1 ? 0x3F800000u : 0u));
        CHECK(word(body.data()+36)==0);
    }
    pad.buttons=0; update(); input.write(body);
    CHECK(word(body.data()+36)==0x3F800000 && word(body.data()+52)==0x3F800000);
    update(); input.write(body); CHECK(word(body.data()+36)==0 && word(body.data()+52)==0);
    pad.buttons=0x1000; update(); pad={}; update(); input.write(body);
    CHECK(word(body.data()+36)==0 && detect(0x822C9050)==2);
    for (int axis:{32767,30000,10409,-32767,-30000,-10409}) {
        core::RaceInput normal, faster;
        std::array<uint8_t,8> reference{}, scaled{};
        pad={}; pad.connected=true; pad.rt=255; pad.rx=int16_t(axis); pad.ry=int16_t(axis);
        for (unsigned step=0;step<80;++step) {
            normal.update(pad,1.0f/60.0f);
            normal.detect(0x822CDEE0,detector,result,source,reference);
            for (unsigned substep=0;substep<rate;++substep) {
                faster.update(pad,(1.0f/60.0f)*(1.0f/float(rate)),rate);
                faster.detect(0x822CDEE0,detector,result,source,scaled);
            }
            CHECK(reference==scaled);
        }
    }
    if (rate>1) {
        core::RaceInput wipe; shared={}; pad={}; pad.connected=true; pad.rt=255; pad.rx=10409;
        const auto move=[&] { wipe.update(pad,(1.0f/60.0f)*(1.0f/float(rate)),rate); wipe.detect(0x822CDEE0,detector,result,source,shared); };
        move(); CHECK(shared[5]==0);
        shared[5]=100; move(); CHECK(shared[5]==100); // A guest hand reset discards the prior fraction.
        pad.rt=0; move(); pad.rt=255; move(); CHECK(shared[5]==100); // A new gesture starts without that fraction too.
    }
    // Re-quantizing a partial move across zero used to leave +/-1 after a nominal step.
    for (int sign:{-1,1}) {
        core::RaceInput normal, faster;
        std::array<uint8_t,8> reference{}, scaled{};
        for (unsigned at:{4u,6u}) {
            const auto initial=uint16_t(int16_t(sign*2));
            reference[at]=scaled[at]=uint8_t(initial>>8);
            reference[at+1]=scaled[at+1]=uint8_t(initial);
        }
        pad={}; pad.connected=true; pad.rt=255;
        pad.rx=int16_t(-sign*11269); pad.ry=int16_t(sign*11269);
        for (unsigned step=0;step<8;++step) {
            normal.update(pad,1.0f/60.0f);
            normal.detect(0x822CDEE0,detector,result,source,reference);
            for (unsigned substep=0;substep<rate;++substep) {
                faster.update(pad,(1.0f/60.0f)*(1.0f/float(rate)),rate);
                faster.detect(0x822CDEE0,detector,result,source,scaled);
            }
            CHECK(reference==scaled);
            if (!step) CHECK((scaled==std::array<uint8_t,8>{}));
        }
    }
    // Each stroke discards its overshoot, so substep threshold timing can accumulate one sample's difference per stroke.
    const auto strokes=[&](unsigned k) {
        core::RaceInput swim;
        std::array<uint8_t,96> state{};
        std::vector<float> times;
        pad={}; pad.connected=true; swim.update(pad,(1.0f/60.0f)*(1.0f/float(k)),k);
        swim.detect(0x822CE118,state,result,source,shared);
        pad.buttons=0x4000;
        for (unsigned step=1;step<=180*k;++step) {
            swim.update(pad,(1.0f/60.0f)*(1.0f/float(k)),k);
            if (swim.detect(0x822CE118,state,result,source,shared)==1) times.push_back(float(step)/float(k));
        }
        return times;
    };
    const auto reference=strokes(1), scaled=strokes(rate);
    CHECK(reference.size()==scaled.size());
    for (size_t i=0;i<reference.size();++i)
        CHECK(std::fabs(reference[i]-scaled[i])<=float(i+1)*(1.0f-1.0f/float(rate))+0.0001f);
    // A held crouch keeps its elapsed duration when the race switches rates.
    core::RaceInput transition; pad.buttons=0x1000;
    for (unsigned i=0;i<3;++i) transition.update(pad,1.0f/60.0f);
    for (unsigned i=1;i<=3*rate;++i) {
        transition.update(pad,(1.0f/60.0f)*(1.0f/float(rate)),rate);
        CHECK(transition.detect(0x822C8778,detector,result,source,shared)==(i==3*rate ? 1u : 0u));
    }
}
static void menu_rate(unsigned rate) {
    core::MenuPad menu;
    core::PadState pad; pad.connected=true; pad.lx=32767;
    for (unsigned step=1;step<=120*rate;++step) {
        pad.buttons=step==2 ? 0x1000 : 0;
        const bool repeat=step>=1+24*rate && (step-1-24*rate)%(6*rate)==0;
        CHECK(menu.update(pad,true,rate)==uint16_t((step==1 || repeat ? 8 : 0)|(step==2 ? 0x1000 : 0)));
    }
    pad={}; CHECK(menu.update(pad,true,rate)==0);
    pad.connected=true; pad.lx=32767;
    CHECK(menu.update(pad,false,rate)==0);
    core::MenuPad transition;
    CHECK(transition.update(pad,true)==8);
    for (unsigned step=0;step<12;++step) CHECK(transition.update(pad,true)==0);
    for (unsigned step=1;step<=12*rate;++step) CHECK(transition.update(pad,true,rate)==(step==12*rate ? 8 : 0));
    for (unsigned step=1;step<=6;++step) CHECK(transition.update(pad,true,1)==(step==6 ? 8 : 0));
    core::MenuProgress progress;
    const core::MenuAction action{1,0,4};
    for (unsigned step=1;step<=30*rate;++step) CHECK(progress.update(1,action,action,false,rate)==(step==30*rate));
    CHECK(!progress.update(1,action,action,true,rate));
    for (unsigned step=0;step<15;++step) CHECK(!progress.update(1,action,action,false));
    for (unsigned step=1;step<=15*rate;++step) CHECK(progress.update(1,action,action,false,rate)==(step==15*rate));
    CHECK(!progress.update(2,action,action,false,rate));
}
int main() try {
    _putenv_s("CORE_ARM_REACH","pose");
    // Captured from the unchanged x1 implementation before the logic-rate adaptation.
    CHECK(input_bytes()==0x6f404c6d47740152ull);
    CHECK(input_bytes(1)==0x6f404c6d47740152ull);
    // Full body, 27 detectors, results, source and shared bytes captured before x3/x4 were enabled.
    CHECK(input_bytes(2)==0x7b78484cf927b46bull);
    CHECK(input_bytes(3)==0x4636900cbe1f5621ull);
    CHECK(input_bytes(4)==0x1081c048168f07f0ull);
    for (unsigned rate:{1u,2u,3u,4u}) {rate_input(rate); menu_rate(rate);}
    std::puts("logic-rate input bytes / edges / counters / wiping / swimming / menu durations passed");
} catch (const std::exception& error) { std::fprintf(stderr,"%s\n",error.what()); return 1; }
