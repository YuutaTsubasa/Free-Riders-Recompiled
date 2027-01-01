// SPDX-License-Identifier: GPL-3.0-or-later
#include "logic_rate.h"
#include "live/race_skip.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <thread>

using namespace core;
static void clock_bytes() {
    std::array<uint8_t,96> bytes;
    for(unsigned i=0;i<bytes.size();++i)bytes[i]=uint8_t(i*37);
    const auto original=bytes;
    unsigned reads=0,writes=0;
    auto read=[&](unsigned offset,unsigned width) {++reads;uint32_t n=0;for(unsigned i=0;i<width;++i)n=(n<<8)|bytes[offset+i];return n;};
    auto write=[&](unsigned offset,uint32_t value,unsigned width) {++writes;for(unsigned i=0;i<width;++i)bytes[offset+i]=uint8_t(value>>(8*(width-i-1)));};
    apply_logic_step(1,read,write);assert(bytes==original && reads==0 && writes==0);
    write(0,0x821AAA50,4);write(4,0x3F800000,4);write(12,0x42700000,4);
    write(16,0x3C888889,4);write(20,0x3F800000,4);write(40,0x3F800000,4);
    const auto base=bytes;
    constexpr uint32_t expected[][3]={{0x41055556,0x3C088889,0x3F000000},
        {0x40B1C71E,0x3BB60B62,0x3EAAAAAB},{0x40855556,0x3B888889,0x3E800000}};
    for(unsigned rate:{2u,3u,4u}) {
        bytes=base;apply_logic_step(rate,read,write);
        assert(read(32,4)==expected[rate-2][0] && read(36,4)==expected[rate-2][1] &&
            read(40,4)==expected[rate-2][2] && read(91,1)==0);
        for(unsigned i=0;i<bytes.size();++i)if((i<32 || i>=44) && i!=91)assert(bytes[i]==base[i]);
    }
    bytes=base;write(20,0x40000000,4);const auto invalid=bytes;bool threw=false;
    try{apply_logic_step(2,read,write);}catch(const std::runtime_error&){threw=true;}
    assert(threw && bytes==invalid);
}
static void lifetime() {
    LogicRateEpoch e;
    LogicRateObservation v{0x1000,0x2000,8,true,false};
    std::array<uint32_t,3> counts{101,77,303};
    e.constructed(v.object);e.publish(v,2,false,counts);assert(!e.active && !e.latched);
    v.ready=true;e.publish(v,2,false,counts);
    assert(e.selected==2 && e.active && !e.aligned && e.steps==1);
    v.phase=10;
    ++counts[0];++counts[2];e.publish(v,1,false,counts);
    assert(e.selected==2 && e.aligned && e.value[0]==101 && e.value[1]==77 && e.value[2]==303);
    ++counts[0];++counts[2];v.paused=true;e.publish(v,1,false,counts);
    assert(e.selected==2 && !e.aligned && e.steps==2 && e.value[0]==102);
    counts[0]+=100;counts[2]+=100;e.publish(v,1,false,counts);assert(e.steps==2 && e.value[0]==152);
    v.paused=false;e.publish(v,1,false,counts);assert(!e.aligned && e.steps==3);
    ++counts[0];++counts[2];e.publish(v,1,false,counts);assert(e.aligned && e.value[0]==152);
    v.phase=12;e.publish(v,2,false,counts);assert(!e.active && e.selected==2);
    v.phase=8;e.publish(v,2,false,counts);
    assert(e.steps==1 && !e.aligned && e.selected==2);
    v.phase=12;e.publish(v,2,false,counts);
    v.phase=1;e.publish(v,2,false,counts);assert(!e.latched);
    v.phase=8;e.publish(v,2,true,counts);
    assert(e.selected==1 && std::string_view(e.reason)=="network_session");
    e.constructed(v.object);v.supported=false;e.publish(v,2,false,counts);
    assert(e.selected==1 && std::string_view(e.reason)=="unknown_race");
    e.constructed(v.object);v.supported=true;v.phase=10;e.publish(v,2,false,counts);
    assert(e.selected==1 && std::string_view(e.reason)=="late_attachment");
    e.constructed(v.object);e.publish(v,1,false,counts);
    assert(e.selected==1 && e.aligned && std::string_view(e.reason)=="requested");
    assert(logic_rate_race_table(2,0)==0x8219EC60 && logic_rate_race_table(99,0)==0);
    e.constructed(v.object);v.phase=8;v.network=true;e.publish(v,2,false,counts);
    assert(e.selected==1 && std::string_view(e.reason)=="network_session");v.network=false;
    e.constructed(v.object);e.publish(v,2,false,counts);
    const auto generation=e.generation;
    e.publish(v,3,false,counts);
    assert(e.generation==generation+1 && e.selected==3 && e.steps==1);
    for(unsigned k=2;k<=4;++k) {
        e.constructed(v.object);v.phase=8;
        unsigned aligned=0;
        for(unsigned i=0;i<60*k;++i){e.publish(v,k,false,counts);aligned+=e.aligned;++counts[0];++counts[2];v.phase=10;}
        assert(aligned==60 && e.steps==60*k);
    }
}
static void retry_epoch() {
    for(unsigned rate:{2u,3u,4u})for(unsigned retry_phase:{0u,1u,7u,8u,9u}) {
        LogicRateEpoch e;
        LogicRateObservation v{1,2,8,true,false,true};
        e.publish(v,rate,false,{101,77,303});
        v.phase=11;e.publish(v,rate,false,{102,78,304});
        const auto generation=e.generation;
        v.phase=retry_phase;e.publish(v,2,false,{7,0,9});
        assert(e.generation==generation+1 && !e.ended);
        if(retry_phase!=8)assert(!e.latched && !e.active && e.steps==0);
        v.phase=8;e.publish(v,4,false,{8,1,10});
        assert(e.active && e.selected==4 && e.steps==1 && !e.aligned);
        assert((e.source==std::array<uint32_t,3>{8,1,10}));
        assert(e.value==e.source && e.ordinal_value==e.value);
        assert((e.remainder==std::array<uint32_t,3>{}) && e.ordinal_late68==0);
        v.phase=10;e.publish(v,1,false,{9,2,11});assert(e.selected==4);
    }
    // Phase 2 resets +68; the phase-8 latch must follow it, including on Retry.
    LogicRateEpoch e;
    LogicRateObservation v{1,2,1,true,false,false};
    for(unsigned phase=1;phase<=8;++phase) {
        v.phase=phase;v.ready=phase==8;
        e.publish(v,3,false,{100+phase,phase==1?900u:phase-2,300+phase});
        assert(e.active==(phase==8));
    }
    assert(e.source[1]==6 && e.value[1]==6 && e.remainder[1]==0);
}
static void countdown_boundary() {
    std::map<uint32_t,uint32_t> memory;
    auto region=[&](uint32_t address,unsigned size){for(unsigned i=0;i<size;i+=4)memory[address+i]=0;};
    region(0x1000,164);region(0x2000,2196);region(0x3000,32);region(0x4000,28);
    region(0x5000,44);region(0x6000,4);region(0x7000,4);region(0x83E52FDC,4);
    auto read=[&](uint32_t address,unsigned width){assert(width==4);return memory.at(address);};
    auto readable=[&](uint64_t address,unsigned width){
        for(unsigned i=0;i<width;i+=4)if(address+i>UINT32_MAX || !memory.contains(uint32_t(address+i)))return false;
        return address && !(address&3);
    };
    auto ready=[&]{return logic_rate_countdown_ready(0x1000,0x2000,read,readable);};
    assert(ready());
    memory[0x2000+2192]=0x3000;assert(!ready());
    memory[0x3000]=0x4000;memory[0x4000+24]=0x8224F868;memory[0x83E52FDC]=0x5000;
    memory[0x5000+20]=1;memory[0x5000+36]=0x6000;memory[0x5000+40]=0x6004;assert(!ready());
    memory[0x6000]=0x7000;assert(ready());
    memory[0x5000+20]=UINT32_MAX;assert(!ready());memory[0x5000+20]=1;
    memory[0x5000+40]=0x6000;assert(!ready());memory[0x5000+40]=0x6004;
    memory[0x4000+24]=0x8224F86C;assert(!ready());
    memory[0x1000+160]=1;assert(ready());
}
static void counters_and_session() {
    active_logic_rate=1;assert(logic_rate_counter(56,0xFFFFFFFF)==0xFFFFFFFF);
    active_logic_rate=2;logic_counter_source[1]=100;logic_counter_value[1]=70;logic_counter_remainder[1]=1;
    assert(logic_rate_counter(68,100)==70 && logic_rate_counter(68,101)==71);
    assert(logic_session_import("__imp__XamSessionCreateHandle"));
    assert(logic_session_import("__imp__XamSessionRefObjByHandle"));
    assert(!logic_session_import("__imp__XamNuiIdentityGetSessionId"));
    bool rejected=false;try{logic_rate_session_attempt();}catch(const std::runtime_error&){rejected=true;}
    assert(rejected && network_session_seen && logic_rate()==2);
    active_logic_rate=1;network_session_seen=false;logic_rate_session_attempt();assert(network_session_seen);
}
static void completion_configuration() {
    for(unsigned rate:{1u,2u,3u,4u})for(bool completion:{false,true})for(bool telemetry:{false,true}) {
        bool rejected=false;
        try{validate_logic_rate_configuration(rate,completion,telemetry);}
        catch(const std::runtime_error& error) {
            rejected=true;assert(std::string_view(error.what()).find("CORE_SCHED_COMPLETION=1")!=std::string_view::npos);
        }
        assert(rejected==(!completion && (rate>1 || telemetry)));
    }
}
static void paused_ordinals() {
    for(unsigned rate:{2u,3u,4u})for(unsigned prior=0;prior<rate;++prior)
        for(unsigned paused=1;paused<=2*rate+1;++paused)for(uint32_t initial:{11u,12u,23u,0xFFFFFFFEu}) {
            LogicRateEpoch e;
            LogicRateObservation v{0x1000,0x2000,8,true,false,true};
            std::array<uint32_t,3> counts{initial,77,initial};
            e.publish(v,rate,false,counts);v.phase=10;
            // Finish the entry group, then pause at a group boundary to vary the observed remainder.
            for(unsigned step=1;step<rate;++step) {++counts[0];++counts[2];e.publish(v,rate,false,counts);}
            v.paused=true;
            for(unsigned step=0;step<prior;++step) {++counts[0];++counts[2];e.publish(v,rate,false,counts);}
            v.paused=false;++counts[0];++counts[2];e.publish(v,rate,false,counts);
            const auto start=e.snapshot();
            const uint32_t pending=start.ordinal(56,counts[0]);
            assert(start.remainder[0]==prior && !start.aligned);
            unsigned evaluations=0;
            v.paused=true;
            for(unsigned step=0;step<paused;++step) {
                ++counts[0];++counts[2];e.publish(v,rate,false,counts);
                const auto s=e.snapshot();
                assert(!s.aligned && s.ordinal(56,counts[0])==pending);
                assert(s.ordinal(68,77)==77 && s.counter(68,77)==77);
                assert(s.playback_counter(counts[2])==e.value[2]);
                assert(s.playback_step()==(e.remainder[2]+1==rate));
            }
            v.paused=false;
            for(unsigned step=1;step<rate;++step) {
                ++counts[0];++counts[2];e.publish(v,rate,false,counts);
                const auto s=e.snapshot();
                assert(s.ordinal(56,counts[0])==pending && s.ordinal(76,counts[2])==pending);
                if(s.aligned) {++evaluations;assert((s.ordinal(56,counts[0])%12==0)==(pending%12==0));}
            }
            assert(evaluations==1);
            // Reconciliation must not lose a modulo ordinal that begins the next active group.
            ++counts[0];++counts[2];e.publish(v,rate,false,counts);
            const uint32_t next=e.snapshot().ordinal(56,counts[0]);
            assert(next==e.value[0]);evaluations=0;
            for(unsigned step=1;step<rate;++step) {
                ++counts[0];++counts[2];e.publish(v,rate,false,counts);
                const auto s=e.snapshot();assert(s.ordinal(56,counts[0])==next);
                if(s.aligned) {++evaluations;assert((s.ordinal(56,counts[0])%12==0)==(next%12==0));}
            }
            assert(evaluations==1);
        }
    // The reports' two boundary cases: preserve both pending12 and the group after pending11.
    for(uint32_t initial:{11u,12u}) {
        LogicRateEpoch e;LogicRateObservation v{1,2,8,true,false,true};
        e.publish(v,2,false,{initial,77,initial});v.phase=10;v.paused=true;
        e.publish(v,2,false,{initial+1,77,initial+1});v.paused=false;
        e.publish(v,2,false,{initial+2,77,initial+2});
        assert(e.aligned && e.snapshot().ordinal(56,initial+2)==initial);
        e.publish(v,2,false,{initial+3,77,initial+3});
        e.publish(v,2,false,{initial+4,77,initial+4});
        assert(e.aligned && e.snapshot().ordinal(56,initial+4)==initial+1);
    }
}
static void late_and_frozen_counters() {
    for(unsigned rate:{2u,3u,4u})for(uint32_t initial:{77u,0xFFFFFFFEu}) {
        LogicRateEpoch e;LogicRateObservation v{1,2,8,true,false,true};
        std::array<uint32_t,3> raw{100,initial,200};
        for(unsigned step=0;step<8*rate;++step) {
            e.publish(v,rate,false,raw);v.phase=10;
            const auto s=e.snapshot();
            // 824B1460 advances +68 after publication; the first native group sees initial+1.
            const uint32_t late=raw[1]+1;
            assert(s.ordinal(68,late)==uint32_t(initial+step/rate+1));
            assert(s.counter(68,late)==uint32_t(initial+(step+1)/rate));
            if(s.aligned)assert(s.ordinal(68,late)==s.counter(68,late));
            ++raw[0];++raw[1];++raw[2];
        }
        e.constructed(v.object);v.phase=8;
        for(unsigned step=0;step<8*rate;++step) {
            e.publish(v,rate,false,{100,initial,200});v.phase=10;
            assert(e.snapshot().ordinal(68,initial)==initial && e.snapshot().counter(68,initial)==initial);
        }
    }
    // Model the actual producer order: observe the previous late write, publish, then optionally write +68.
    for(unsigned rate:{2u,3u,4u})for(unsigned pattern=0;pattern<(1u<<rate);++pattern)
        for(unsigned pause_at=0;pause_at<rate;++pause_at)for(uint32_t initial:{77u,0xFFFFFFFFu}) {
            LogicRateEpoch e;LogicRateObservation v{1,2,8,true,false,true};
            uint32_t raw=initial;unsigned observed_active=0;
            for(unsigned step=0;step<rate;++step) {
                if(step && step==pause_at) {
                    v.paused=true;e.publish(v,rate,false,{100,raw,200});
                    // Paused-only late writes must not consume the interrupted gameplay group's ordinal.
                    for(unsigned paused=0;paused<3;++paused) {
                        ++raw;e.publish(v,rate,false,{100,raw,200});
                    }
                    ++raw;v.paused=false;
                }
                e.publish(v,rate,false,{100,raw,200});v.phase=10;
                if(pattern&(1u<<step)) {++raw;++observed_active;}
                const auto s=e.snapshot();
                const uint32_t expected=initial+(observed_active+rate-1)/rate;
                assert(s.ordinal(68,raw)==expected);
                if(step+1==rate)assert(s.aligned);
            }
        }
}
static void coherent_publication() {
    const LogicRateSnapshot a{2,false,{1000,2000,3000},{255,511,767},{1,1,1},{250,500,750},5};
    const LogicRateSnapshot b{3,true,{1001,2001,3001},{256,512,768},{0,2,2},{251,501,751},8};
    auto same=[](const LogicRateSnapshot& x,const LogicRateSnapshot& y) {
        return x.rate==y.rate && x.aligned==y.aligned && x.source==y.source &&
            x.value==y.value && x.remainder==y.remainder && x.ordinal_value==y.ordinal_value &&
            x.ordinal_late68==y.ordinal_late68;
    };
    publish_logic_rate_state(a);
    const auto retained=logic_rate_snapshot();publish_logic_rate_state(b);
    assert(same(retained,a) && retained.counter(56,1001)==256 && !retained.aligned);
    assert(retained.playback_step() && retained.playback_counter(3001)==768);
    std::atomic<bool> start=false,done=false;
    std::atomic<unsigned> reads=0;
    std::thread reader([&] {
        start=true;
        do {
            const auto s=logic_rate_snapshot();assert(same(s,a) || same(s,b) || same(s,{}));
            assert(s.playback_step());
            // A publication between conversion and alignment cannot alter this invocation's snapshot.
            const auto value=s.counter(56,1001);std::this_thread::yield();
            assert(value==(s.rate==1?1001:256) && s.aligned==(s.rate!=2));++reads;
        }while(!done.load());
    });
    while(!start.load())std::this_thread::yield();
    for(unsigned i=0;i<100000;++i)publish_logic_rate_state(i%3==0?a:i%3==1?b:LogicRateSnapshot{});
    done=true;reader.join();assert(reads.load()>0);
    publish_logic_rate_state({});
}
static void snapshot_fast_path_and_fields() {
    publish_logic_rate_state({});
    const auto version=logic_publication.load();
    const auto source=logic_counter_source[0].load();
    LogicRateSnapshot unchanged;unchanged.source[0]=source+1;
    publish_logic_rate_state(unchanged);
    assert(logic_publication==version && logic_counter_source[0]==source);
    // Even a preempted publisher cannot make an x1 reader spin or touch its tuple.
    logic_publication=version+1;
    const auto native=logic_rate_snapshot<255>();
    assert(native.rate==1 && native.aligned && native.counter(76,512)==512);
    logic_publication=version;

    const LogicRateSnapshot state{2,true,{100,200,511},{50,100,255},{1,1,1},{50,101,255},1};
    publish_logic_rate_state(state);
    const auto flags=logic_rate_snapshot<1>();
    static_assert(sizeof(flags)<=8);
    assert(flags.rate==2 && flags.aligned);
    const auto clock68=logic_rate_snapshot<4>();
    assert(clock68.counter(68,201)==101 && clock68.source[0]==0 && clock68.source[2]==0);
    const auto periodic68=logic_rate_snapshot<32>();
    assert(periodic68.ordinal(68,201)==102 && periodic68.value[1]==0);
    const auto notification=logic_rate_snapshot<65>();
    assert(notification.aligned && notification.ordinal(76)==255 && notification.source[2]==0);
    auto next=state;next.source[2]=512;next.aligned=false;publish_logic_rate_state(next);
    // A later guest raw +76 read is deliberately absent from notification ordinal selection.
    assert(notification.ordinal(76)==255 && notification.aligned);

    std::atomic<bool> entered=false,finished=false;
    logic_publication.fetch_add(1);
    std::thread reader([&]{entered=true;const auto s=logic_rate_snapshot<65>();assert(s.rate==2 && !s.aligned);finished=true;});
    while(!entered.load())std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));assert(!finished.load());
    logic_publication.fetch_add(1);logic_publication.notify_all();reader.join();assert(finished.load());
    publish_logic_rate_state({});
}
static void pacing() {
    live::RaceCatchup original,explicit_one;
    double now=0;
    for(unsigned i=0;i<2000;++i) {
        now+=i%31==0?40:8;explicit_one.rate(1);
        const auto a=original.next(now,true),b=explicit_one.next(now,true);
        assert(a.skip==b.skip && std::bit_cast<uint64_t>(a.wait_ms)==std::bit_cast<uint64_t>(b.wait_ms));
    }
    for(unsigned rate:{1u,2u,3u,4u}) {
        live::RaceCatchup fast;fast.rate(rate);fast.next(0,true);now=0;
        live::RaceCatchup::Decision d{};
        for(unsigned i=0;i<3600*rate;++i){now+=std::max(0.0,d.wait_ms)+4;d=fast.next(now,true);}
        assert(std::abs(fast.speed()-1)<.001 && fast.total_skips()==0);
        assert(std::abs(d.wait_ms-(1000.0/(60*rate)-4))<1e-6);
        live::RaceCatchup slow;slow.rate(rate);slow.next(0,true);now=0;
        for(unsigned i=0;i<600*rate;++i){now+=20;slow.next(now,true);}
        assert(slow.speed()<1 && slow.race_frames()==600*rate && slow.resyncs()>0);
    }
}
static void all_rate_selection() {
    for(unsigned rate:{1u,2u,3u,4u})for(unsigned kind=0;kind<=4;++kind)for(unsigned variant:{0u,1u}) {
        assert(logic_rate_race_table(kind,variant)!=0);
        LogicRateEpoch e;
        LogicRateObservation v{1,2,8,true,false,true,kind==4};
        e.publish(v,rate,false,{0xFFFFFFFE,77,301});
        const unsigned expected=kind==4?1:rate;
        assert(e.selected==expected && e.active==(expected>1));
        v.phase=10;
        for(unsigned step=1;step<4*rate;++step) {
            e.publish(v,1,false,{uint32_t(0xFFFFFFFE+step),77,301+step});
            assert(e.selected==expected && e.snapshot().rate==expected);
            if(expected>1)assert(e.aligned==((step+1)%rate==0));
        }
        v.paused=true;e.publish(v,1,false,{100,77,400});
        assert(e.selected==expected && !e.advancing);
        v.phase=12;e.publish(v,rate,false,{101,77,401});assert(e.snapshot().rate==1);
        e.constructed(v.object);v.phase=8;v.paused=false;
        e.publish(v,rate,true,{100,77,400});assert(e.selected==1);
    }
    for(unsigned rate:{1u,2u,3u,4u}) {
        active_logic_rate=rate;network_session_seen=false;
        bool rejected=false;try{logic_rate_session_attempt();}catch(const std::runtime_error&){rejected=true;}
        assert(network_session_seen && rejected==(rate>1) && logic_rate()==rate);
    }
    active_logic_rate=1;network_session_seen=false;
}
int main() {
    assert(parse_logic_rate("1")==1 && parse_logic_rate("2")==2 && parse_logic_rate("3")==3 && parse_logic_rate("4")==4);
    for(auto bad:{"","0","5","-1","2.0"," 2","2x","3 ","03","4x"}) {
        bool threw=false;try{parse_logic_rate(bad);}catch(const std::runtime_error&){threw=true;}assert(threw);
    }
    clock_bytes();lifetime();retry_epoch();countdown_boundary();counters_and_session();completion_configuration();all_rate_selection();
    paused_ordinals();late_and_frozen_counters();coherent_publication();snapshot_fast_path_and_fields();pacing();std::puts("logic_rate_test: ok");
}
