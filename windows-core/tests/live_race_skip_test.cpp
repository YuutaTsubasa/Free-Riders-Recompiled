// SPDX-License-Identifier: GPL-3.0-or-later
// Race catch-up rule (live/race_skip.h) on a simulated clock. No GPU, no game.
#include "live/race_skip.h"
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <vector>

using core::live::RaceCatchup;
static int failures=0;
#define CHECK(x) do{if(!(x)){std::fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#x);++failures;}}while(0)
static const double step=1000.0/60;
// Runs a race: each drawn update takes drawn_ms of work, an undrawn one undrawn_ms, and every wait is taken.
struct Sim {
    RaceCatchup rule;double now=1000;RaceCatchup::Decision d{};std::vector<bool> skipped;
    explicit Sim(RaceCatchup::Config c={}):rule(c) {rule.next(now,true);}
    void update(double drawn_ms,double undrawn_ms) {
        now+=std::max(d.wait_ms,0.0);
        now+=d.skip?undrawn_ms:drawn_ms;d=rule.next(now,true);skipped.push_back(d.skip);
    }
    void run(unsigned frames,double drawn_ms,double undrawn_ms) {for(unsigned i=0;i<frames;++i)update(drawn_ms,undrawn_ms);}
    unsigned longest() const {unsigned best=0,n=0;for(bool s:skipped){n=s?n+1:0;best=std::max(best,n);}return best;}
};
static void switch_values() {
    CHECK(core::live::race_frameskip_enabled("on") && !core::live::race_frameskip_enabled("off"));
    for(auto bad:{"","1","ON"}){bool threw=false;try{core::live::race_frameskip_enabled(bad);}catch(const std::exception&){threw=true;}CHECK(threw);}
}
static void not_racing() {
    RaceCatchup r;for(int i=0;i<100;++i){const auto d=r.next(i*100.0,false);CHECK(!d.skip && d.wait_ms<0);}
    CHECK(!r.total_skips() && !r.race_frames());
    const auto first=r.next(10000,true);CHECK(!first.skip && first.wait_ms<0); // the race's first Present starts the schedule
}
static void on_time() {
    Sim s;s.run(3600,8,8);                                                    // keeps 60: every update waits, none skipped
    CHECK(!s.rule.total_skips() && !s.rule.resyncs());
    CHECK(s.d.wait_ms>8 && s.d.wait_ms<9);                                    // waits out the rest of its step
    CHECK(std::abs(s.rule.speed()-1)<0.001);
}
static void slightly_late() {
    Sim s;s.run(100,8,8);
    s.update(step+10,8);                                                      // one long update, less than a step behind
    CHECK(!s.d.skip && s.d.wait_ms==0 && std::abs(s.rule.late_ms()-10)<0.1);
    s.update(8,8);CHECK(!s.d.skip && s.d.wait_ms==0 && s.rule.late_ms()<2);   // the next ones win it back without waiting
    s.update(8,8);CHECK(!s.d.skip && s.d.wait_ms>0 && !s.rule.late_ms());     // back on the schedule, not ahead of it
    CHECK(!s.rule.total_skips());
    // A hair too slow: drawn nearly always, one skip each time a whole step has built up.
    Sim hair;hair.run(6000,step+0.1,8);
    CHECK(hair.rule.total_skips()>=50 && hair.rule.total_skips()<=80 && hair.longest()==1 && !hair.rule.resyncs());
    CHECK(std::abs(hair.rule.speed()-1)<0.005);
}
static void cannot_hold_60() {
    Sim i5;i5.run(100,8,8);i5.run(3600,29.6,8);                               // the i5 frame without blends: full game speed
    CHECK(i5.rule.total_skips()>0 && !i5.rule.resyncs() && std::abs(i5.rule.speed()-1)<0.01);
    CHECK(i5.longest()<=3);CHECK(i5.rule.undrawn_ms()>7 && i5.rule.undrawn_ms()<9);
    unsigned undrawn=0;for(bool x:i5.skipped)undrawn+=x;CHECK(undrawn>1900 && undrawn<2300);// about 1.5 undrawn per drawn: 24 images a second
    Sim slow;slow.run(3600,40,8);CHECK(std::abs(slow.rule.speed()-1)<0.02 && slow.longest()==3);
}
static void long_stall() {
    Sim s;s.run(100,8,8);const auto before=s.rule.total_skips();
    s.update(2000,8);                                                         // a load-sized stall
    CHECK(!s.d.skip && s.d.wait_ms==0 && s.rule.resyncs()==1);                // given up: no burst of undrawn updates
    s.run(200,8,8);CHECK(s.rule.total_skips()==before && s.rule.resyncs()==1);
    // Just under the limit still catches up, and is capped.
    Sim near;near.run(100,8,8);near.update(90,8);CHECK(near.d.skip);near.run(20,8,8);CHECK(near.rule.total_skips()>=1 && near.longest()<=3 && !near.rule.resyncs());
}
static void consecutive_cap() {
    RaceCatchup::Config c;c.max_skips=2;
    Sim t(c);t.run(100,8,8);t.skipped.clear();t.run(500,26,16);               // far behind for a long time
    CHECK(t.longest()==2);CHECK(t.rule.total_skips()>0);                      // every third update at least is drawn
    Sim three;three.run(100,8,8);three.skipped.clear();three.run(500,40,16);CHECK(three.longest()==3);// the default
}
static void undrawn_too_slow() {
    Sim s;s.run(100,8,8);s.skipped.clear();s.run(3000,25,20);                 // the game itself is too slow: undrawn gains nothing
    CHECK(s.rule.undrawn_ms()>=step);CHECK(s.rule.blocked()>0);
    unsigned skips=0;for(bool x:s.skipped)skips+=x;CHECK(skips<3000/30);      // only the probes, and the screen keeps its frames
    s.skipped.clear();const auto probes=s.rule.total_skips();s.run(600,25,8);
    CHECK(s.rule.undrawn_ms()<step);CHECK(s.rule.total_skips()>probes+20);    // undrawn got fast again: skipping resumes
}
static void warmup() {
    Sim s;s.update(step+step+5,8);s.update(step+step+5,8);CHECK(!s.d.skip);   // a slow start of a race draws
    CHECK(!s.rule.total_skips());
    RaceCatchup::Config c;c.warmup_frames=0;Sim t(c);t.update(step+step+5,8);CHECK(t.d.skip);
}
static void race_end_resets() {
    Sim s;s.run(600,29.6,8);CHECK(s.rule.total_skips()>0);const auto total=s.rule.total_skips();
    s.now+=100;const auto d=s.rule.next(s.now,false);                         // results, menu, pause
    CHECK(!d.skip && d.wait_ms<0 && !s.rule.race_frames() && !s.rule.race_skips() && !s.rule.undrawn_ms() && !s.rule.resyncs());
    CHECK(s.rule.total_skips()==total);                                       // the lifetime count stays for the log
    s.now+=60000;const auto next=s.rule.next(s.now,true);CHECK(!next.skip);   // a minute of menus is no debt
    s.d=next;s.skipped.clear();s.run(100,8,8);CHECK(s.rule.total_skips()==total && !s.rule.resyncs());
}
static void rate_transitions() {
    // Preserve pre-x3 x1/x2 decisions, wait bits, counters and speed across work, stalls, pause and rate changes.
    RaceCatchup legacy;
    uint64_t hash=14695981039346656037ull;
    double now=1000;
    for(unsigned i=0;i<8000;++i) {
        legacy.rate(i/1000%2+1);
        now+=i%127==0?250:(i%7==0?21:5);
        const auto d=legacy.next(now,i%777!=0);
        for(const auto value:{uint64_t(d.skip),std::bit_cast<uint64_t>(d.wait_ms),legacy.race_frames(),legacy.total_skips(),legacy.resyncs(),legacy.blocked(),std::bit_cast<uint64_t>(legacy.undrawn_ms()),std::bit_cast<uint64_t>(legacy.speed())})
            for(const auto byte:std::bit_cast<std::array<uint8_t,8>>(value)){hash^=byte;hash*=1099511628211ull;}
    }
    CHECK(hash==0xd1a9b270aa97bba1ull);
    for(const auto base:{RaceCatchup::Config{},RaceCatchup::Config{17.1,5.3,2,17,29}}) {
        RaceCatchup switched(base);
        for(unsigned rate:{1u,3u,1u,4u,2u,3u,4u,1u,2u}) {
            switched.rate(rate);
            auto config=base;config.step_ms*=1.0/rate;config.forgive_steps*=rate;
            config.max_skips*=rate;config.warmup_frames*=rate;config.probe_frames*=rate;
            RaceCatchup direct(config);
            const auto total=switched.total_skips();
            double time=1000;
            for(unsigned i=0;i<1500;++i) {
                time+=i%101==0?250:(i%9==0?25:3);
                const bool running=i%401!=0;
                const auto a=switched.next(time,running),b=direct.next(time,running);
                CHECK(a.skip==b.skip && std::bit_cast<uint64_t>(a.wait_ms)==std::bit_cast<uint64_t>(b.wait_ms));
                CHECK(switched.race_frames()==direct.race_frames() && switched.resyncs()==direct.resyncs());
                CHECK(switched.total_skips()-total==direct.total_skips() && switched.blocked()==direct.blocked());
                CHECK(std::bit_cast<uint64_t>(switched.undrawn_ms())==std::bit_cast<uint64_t>(direct.undrawn_ms()));
                CHECK(std::bit_cast<uint64_t>(switched.speed())==std::bit_cast<uint64_t>(direct.speed()));
            }
        }
    }
}
static void rate_durations() {
    for(unsigned rate:{1u,2u,3u,4u}) {
        RaceCatchup rule;rule.rate(rate);
        const double interval=step*(1.0/rate),start=1000;
        rule.next(start,true);
        for(unsigned i=1;i<=30*rate;++i)CHECK(!rule.next(start+(i+1.5)*interval,true).skip);
        CHECK(rule.next(start+(30*rate+2.5)*interval,true).skip);
        unsigned longest=1,run=1;
        for(unsigned i=30*rate+2;i<=100*rate;++i) {
            run=rule.next(start+(i+1.5)*interval,true).skip?run+1:0;
            longest=std::max(longest,run);
        }
        CHECK(longest<=3*rate && !rule.resyncs());
        RaceCatchup capped;capped.rate(rate);capped.next(start,true);
        for(unsigned i=1;i<=30*rate;++i)capped.next(start+i*interval,true);
        double now=start+(30*rate+1)*interval+4*step;
        auto decision=capped.next(now,true);run=0;
        while(decision.skip && run<=3*rate){++run;now+=interval*0.05;decision=capped.next(now,true);}
        CHECK(run==3*rate && !capped.resyncs());
        CHECK(!rule.next(start+4000,true).skip && rule.resyncs()==1);
        const auto paused=rule.next(start+4001,false);
        CHECK(!paused.skip && paused.wait_ms<0 && !rule.race_frames() && !rule.resyncs());
        CHECK(rule.next(start+60000,true).wait_ms<0);
        CHECK(!rule.next(start+60000+interval*0.5,true).skip && !rule.resyncs());
    }
}
int main() {
    switch_values();not_racing();on_time();slightly_late();cannot_hold_60();long_stall();consecutive_cap();undrawn_too_slow();warmup();race_end_resets();
    rate_transitions();rate_durations();
    if(failures){std::fprintf(stderr,"live_race_skip_test: %d failure(s)\n",failures);return 1;}
    std::puts("live_race_skip_test: ok");return 0;
}
