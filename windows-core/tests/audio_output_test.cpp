// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio_output.h"
#include <iostream>
#include <thread>
#include <limits>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while (0)
int main() try {
    std::array<uint8_t,core::audio_bytes> planar{};
    const auto sample=[&](unsigned channel,unsigned at,float value) {
        auto* bytes=planar.data()+(channel*core::audio_samples+at)*4;
        const auto bits=std::bit_cast<uint32_t>(value);
        for (unsigned i=0;i<4;++i) bytes[i]=uint8_t(bits>>((3-i)*8));
    };
    sample(0,0,.25f); sample(1,1,-.5f); sample(2,2,1); sample(3,3,1);
    sample(4,4,1); sample(5,5,-1); sample(0,6,std::numeric_limits<float>::quiet_NaN());
    sample(1,6,std::numeric_limits<float>::infinity()); sample(0,255,.125f);
    const auto stereo=core::downmix_audio(planar.data());
    CHECK(stereo[0]==.25f && stereo[1]==0 && stereo[2]==0 && stereo[3]==-.5f);
    CHECK(stereo[4]==.70710678f && stereo[5]==.70710678f);
    CHECK(stereo[6]==0 && stereo[7]==0); // LFE is omitted.
    CHECK(stereo[8]==.70710678f && stereo[9]==0 && stereo[10]==0 && stereo[11]==-.70710678f);
    CHECK(stereo[12]==0 && stereo[13]==0 && stereo[510]==.125f);
    core::AudioRing ring;
    core::AudioFrame frame; frame.fill(42);
    CHECK(!ring.pop(frame) && ring.underruns()==1);
    for (float value:frame) CHECK(value==0);
    for (unsigned i=0;i<15;++i) { frame.fill(float(i)); ring.push(frame); }
    CHECK(ring.available()==12 && ring.overruns()==3);
    for (unsigned i=3;i<15;++i) { CHECK(ring.pop(frame)); for (float value:frame) CHECK(value==float(i)); }
    CHECK(!ring.pop(frame) && ring.underruns()==2);
    core::AudioRing concurrent;
    std::atomic<bool> done{false};
    std::thread producer([&] {
        core::AudioFrame input;
        for (unsigned i=1;i<=4096;++i) { input.fill(float(i)); concurrent.push(input); }
        done.store(true);
    });
    bool coherent=true;
    float previous=0;
    while (!done.load() || concurrent.available()) {
        if (!concurrent.pop(frame)) continue;
        coherent=coherent && frame[0]>previous;
        for (float value:frame) coherent=coherent && value==frame[0];
        previous=frame[0];
    }
    producer.join(); CHECK(coherent && previous==4096);
    CHECK(core::audio_options(true,nullptr,nullptr,nullptr).enabled);
    CHECK(!core::audio_options(false,nullptr,nullptr,nullptr).enabled);
    CHECK(!core::audio_options(true,nullptr,"1",nullptr).enabled);
    CHECK(core::audio_options(true,"1","1","37").volume==.37f);
    CHECK(core::audio_options(false,"1",nullptr,"100").enabled);
    CHECK(!core::audio_options(true,"0",nullptr,"0").enabled);
    for (const char* invalid:{"", "-1", "101", "abc", "50%", "9999999999999"}) {
        bool rejected=false;
        try { core::audio_options(true,nullptr,nullptr,invalid); } catch (const std::runtime_error&) { rejected=true; }
        CHECK(rejected);
    }
    bool rejected=false;
    try { core::audio_options(true,"yes",nullptr,nullptr); } catch (const std::runtime_error&) { rejected=true; }
    CHECK(rejected);
    std::cout<<"audio conversion / bounded ring / configuration passed\n";
} catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
