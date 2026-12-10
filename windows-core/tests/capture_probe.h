// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "capture/capture.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <thread>
#if CORE_CAPTURE_MODE >= 2

inline void capture_probe_fixture() {
    using core::capture::Probe;
    auto check=[](bool ok,const char* why){if(!ok)throw std::runtime_error(why);};
    {
        Probe::MaskView view;Probe::Masks device{1,2,4,8,16},expected=device;
        check(view.draw(device)==expected && device==Probe::Masks{},"draw consumes only the recorder view");
        check(!view.enter(device) && device==expected,"reader after draw sees original guest masks");
        check(!view.leave(device) && device==Probe::Masks{},"unchanged reader restores the recorder masks");
        check(view.draw(device)==Probe::Masks{},"second draw has no new dirtiness");
        device[0]=32;
        check(!view.enter(device) && device[0]==33,"reader combines accumulated masks with fresh setter bits");
        check(!view.enter(device) && device[0]==33,"nested reader retains outer guest view");
        device[1]|=64;
        check(view.leave(device) && device[1]==66,"setter inside nested reader survives its exit");
        check(view.leave(device) && device==Probe::Masks{},"outer exit preserves guest setters without leaking synthetic dirtiness");
        check(!view.enter(device) && device==Probe::Masks{33,66,4,8,16},"next reader sees setter changes");
        view.leave(device);
        check(view.draw(device)==Probe::Masks{32,64,0,0,0} && device==Probe::Masks{},"reader retains saved and newly set bits without full invalidation");
        check(!view.enter(device),"writer reader entry self-check");
        device={0,UINT64_MAX,0,0,0};
        check(view.leave(device),"82504318-style non-OR stores are detected");
        check(!view.enter(device) && device==Probe::Masks{0,UINT64_MAX,0,0,0},"reader after writer observes real clears, never synthetic ones");
        check(view.draw(device)==Probe::Masks{0,UINT64_MAX&~UINT64_C(66),0,0,0} && device==Probe::Masks{0,UINT64_MAX,0,0,0},"host draw inside reader consumes pending bits and leaves guest bytes intact");
        view.leave(device);
        check(view.draw(device)==Probe::Masks{} && device==Probe::Masks{},"nested host draw consumed the pending invalidation");
        view.guest[0]=1;
        check(view.enter(device),"independent reference detects a guest accumulator mismatch");view.leave(device);
    }
    static_assert(Probe::render_offset(7)==10564 && Probe::render_offset(44)==10420);
    static_assert(Probe::render_offset(0)==10592 && Probe::render_offset(11)==10548);
    static_assert(Probe::render_offset(12)==10544 && Probe::render_offset(16)==10528);
    static_assert(Probe::render_offset(21)==10524 && Probe::render_offset(41)==10444);
    static_assert(Probe::render_offset(42)==10428 && Probe::render_offset(57)==10368);
    static_assert(Probe::render_offset(19)==-1 && Probe::render_offset(63)==-1);
    std::array<std::byte,Probe::device_size> old{},now{};
    auto mask=[&](size_t offset,uint64_t value){value=__builtin_bswap64(value);std::memcpy(now.data()+offset,&value,8);};
    auto compare=[&](Probe& probe) {
        for(size_t at=0;at<now.size();at+=64) {
            const auto n=std::min<size_t>(64,now.size()-at);
            if(std::memcmp(old.data()+at,now.data()+at,n))probe.changed_chunk(uint32_t(at),std::span(old).subspan(at,n),std::span(now).subspan(at,n));
        }
    };
    Probe prime;now[100]=std::byte{1};prime.begin_draw(now,old,false,0);compare(prime);
    check(prime.sample().priming_draws==1 && prime.sample().dirty_misses==0,"first device image primes the oracle");
    now={};mask(0,UINT64_C(1)<<63);mask(8,1);mask(16,(UINT64_C(1)<<7)|(UINT64_C(1)<<44)|(UINT64_C(1)<<19));
    mask(24,UINT64_C(1)<<31);mask(32,UINT64_C(1)<<56);
    for(auto offset:{1920,6016+63*64,0x480,10112,10143,10271,10564,10420,11992,12612,12616,12824,12852,12868,12872,12636,12704,48,59,10908,10915})now[offset]=std::byte{1};
    const auto unchanged=now;
    Probe covered;covered.begin_draw(now,old,true,0x82223344);compare(covered);
    auto s=covered.sample();
    check(s.draws==1 && s.bits==std::array<uint64_t,5>{1,1,3,1,1} && s.bool_draws==1,"all five big-endian mask counts");
    check(!s.dirty_misses && std::equal(now.begin()+40,now.end(),unchanged.begin()+40),"probe leaves non-mask device bytes unchanged");
    check(std::all_of(now.begin(),now.begin()+40,[](auto b){return b==std::byte{};}),"draw clears physical recorder masks");
    now={};mask(24,(UINT64_C(1)<<54)|1);mask(32,(UINT64_C(1)<<45)|(UINT64_C(1)<<54));
    for(auto offset:{1896,1919,10596,10832,10272,10287})now[offset]=std::byte{1};
    Probe windows;windows.begin_draw(now,old,true,0);compare(windows);
    check(!windows.sample().dirty_misses && windows.sample().fetch_slots==1,"fetch low-bit order and auxiliary register/loop windows follow original producer rotations");
    now={};mask(32,UINT64_C(15)<<10);
    for(auto offset:{10776,10780,10784,10788,10790,12720,12732,12823,10440,10942,10943,12024,12056,12059})now[offset]=std::byte{1};
    Probe additions;additions.begin_draw(now,old,true,0);compare(additions);
    check(!additions.sample().dirty_misses,"short register window and step-6 shadows close attributed R0b misses");
    now={};now[10776]=std::byte{1};Probe unmarked;unmarked.begin_draw(now,old,true,0);compare(unmarked);
    check(unmarked.sample().dirty_misses==1,"short render words require their actual mask bits");
    now={};now[1920]=std::byte{1};now[1922]=std::byte{2};now[1984]=std::byte{1};now.back()=std::byte{1};
    Probe missing;missing.begin_draw(now,old,true,0x82224444);compare(missing);s=missing.sample();
    check(s.dirty_misses==4 && s.miss_chunks==3 && s.miss_fields==3,"zero masks cannot conceal unclaimed changed bytes or the short tail chunk");
    check(s.all_zero==1 && s.zero==std::array<uint64_t,5>{1,1,1,1,1},"zero-at-entry masks are counted separately");
    missing.producer(0x825084F8,0x82221111,{0,UINT64_C(1)<<63,8192,0x71602880});
    {
        Probe::HostDraw draw(&missing);
        missing.producer(0x825084F8,0x82221111,{});
        std::jthread foreign([&]{missing.producer(0x825084F8,0x82222222,{});missing.volume(Probe::unlock,4096);});
    }
    missing.volume(Probe::ring,32,2);missing.volume(Probe::up,96);missing.volume(Probe::shader,196);
    s=missing.sample();
    check(s.inside[2]==1 && s.outside[2]==2,"draw nesting is thread-local and foreign producers are outside");
    check(s.bytes==std::array<uint64_t,4>{4096,32,96,196} && s.events[0]==1 && s.events[1]==2,"writer/UP/shader payload volumes keep event meanings");
    check(s.estimate()>.744399999 && s.estimate()<.744400001,"estimate uses ns/B and ns/command converted to microseconds");
    missing.end_frame();s=missing.sample();
    check(s.frame==2 && !s.draws && !s.bytes[0] && !s.outside[2],"frame counters reset after publication");
    missing.window(0,1);missing.report_summary();
    for(unsigned frame=0;frame<9;++frame) {
        missing.begin_draw(now,old,true,0);compare(missing);missing.end_frame();
    }
    missing.begin_draw(now,old,true,0);compare(missing);
    check(!missing.sample().miss_examples_logged && missing.sample().dirty_misses==4,"miss examples stop after eight across frame resets while exact miss counts continue");
    // Recorder integration and the byte oracle are covered by capture_recorder_fixture in all modes.
}
#else
inline void capture_probe_fixture() {}
#endif
