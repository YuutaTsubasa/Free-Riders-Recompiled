// SPDX-License-Identifier: GPL-3.0-or-later
#include "race_telemetry.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <map>
#include <sstream>
#include <string>
#include <vector>

int main() {
    std::map<uint32_t,uint64_t> words;
    std::vector<std::pair<uint32_t,uint32_t>> ranges{{0x83E52FDC,4},{0x83E52F84,4},
        {0x1000,44},{0x2000,4},{0x3000,3328},{0x4000,12},{0x5000,4},{0x6000,84},{0x7000,880},{0x8000,160}};
    auto read=[&](uint32_t a,unsigned n)->std::optional<uint64_t> {
        for (auto [begin,size]:ranges)
            if (a>=begin && uint64_t(a)+n<=uint64_t(begin)+size) return n<=8 ? words[a] : 0;
        return {};
    };
    words[0x83E52FDC]=0x1000; words[0x1000+20]=1; words[0x1000+36]=0x2000; words[0x1000+40]=0x2004;
    words[0x2000]=0x3000; words[0x3000+2460]=7;
    words[0x83E52F84]=0x4000; words[0x4004]=0x5000; words[0x4008]=0x5004; words[0x5000]=0x6000;
    words[0x6000]=0x821A4CE4; words[0x6000+76]=0x7000; words[0x6000+80]=0x7000+880; words[0x7000]=7;
    words[0x8000+148]=3; words[0x7000+844]=1; words[0x7000+852]=1; words[0x3000+2180]=42;
    words[0x3000+288]=std::bit_cast<uint32_t>(1.25f);
    auto s=core::read_race_telemetry(0x8000,read);
    assert(s.valid && !s.finished && s.rings==42 && s.rank==1 && s.lap_count==0 && s.position[0]==1.25);
    // A stale HUD timer or phase exit alone is never a finish.
    words[0x7000+808]=std::bit_cast<uint64_t>(123.0);
    assert(!core::read_race_telemetry(0x8000,read).finished);
    words[0x7000+844]=4; words[0x7000+852]=4;
    for (unsigned i=0;i<3;++i) words[0x7000+(i+2)*8]=std::bit_cast<uint64_t>((i+1)*10000.0);
    assert(!core::read_race_telemetry(0x8000,read).finished);
    words[0x3000+2208]=0x4000; words[0x7000+808]=std::bit_cast<uint64_t>(30000.0); words[0x3000+2184]=41;
    s=core::read_race_telemetry(0x8000,read);
    assert(s.valid && s.finished && s.finish_ms==30000 && s.rings==41 && s.lap_count==3 && s.lap_times[2]==10000);
    // The phase-11 callback sets the finish bit before phase 12 is stored. Present
    // precedes the next completed-step sample; the sample must be written first.
    core::GameplayProgress final_step;
    final_step.start_observed=true; final_step.stage=core::GameplayStage::racing;
    final_step.phase=12; final_step.state=core::GameplayState::outside;
    final_step.tick=2100; final_step.race_tick=1800; final_step.elapsed_ms=30000;
    assert(std::string(core::race_telemetry_stop(final_step,s))=="measurement-complete");
    std::ostringstream final_row;
    core::write_race_telemetry(final_row,final_step,s,33);
    assert(final_row.str().find(",12,outside,")!=std::string::npos);
    assert(final_row.str().find(",41,1,1,30000,10000|10000|10000\n")!=std::string::npos);
    auto unfinished=s; unfinished.finished=false;
    assert(std::string(core::race_telemetry_stop(final_step,unfinished))=="race-window-interrupted");
    auto invalid=s; invalid.valid=false;
    assert(std::string(core::race_telemetry_stop(final_step,invalid))=="race-window-interrupted");
    final_step.phase=11; final_step.state=core::GameplayState::advancing;
    assert(!core::race_telemetry_stop(final_step,unfinished));
    assert(std::string(core::race_telemetry_stop(final_step,s))=="measurement-complete");
    final_step.stage=core::GameplayStage::countdown;
    assert(!core::race_telemetry_stop(final_step,s));
    words[0x7000+24]=std::bit_cast<uint64_t>(9999.0);
    assert(!core::read_race_telemetry(0x8000,read).valid);
    words[0x7000+24]=std::bit_cast<uint64_t>(20000.0);
    words[0x6000+80]=0x7000+879;
    assert(!core::read_race_telemetry(0x8000,read).valid);
    words[0x6000+80]=0x7000+880; words[0x7000]=8;
    assert(!core::read_race_telemetry(0x8000,read).valid);
    words[0x7000]=7; words[0x7000+856]=UINT32_MAX;
    assert(!core::read_race_telemetry(0x8000,read).valid);
    std::ostringstream header,valid,missing;
    core::write_race_telemetry_header(header); core::write_race_telemetry(valid,{},s,0);
    core::write_race_telemetry(missing,{},core::RaceTelemetry{},0);
    const auto columns=[](const std::string& text) {return std::count(text.begin(),text.end(),',');};
    assert(columns(header.str())==27 && columns(valid.str())==27 && columns(missing.str())==27);
    for (unsigned k:{1u,2u,3u,4u}) {
        core::RaceGameplayProgress progress;
        core::GameplayObservation v; v.object=1; v.controller=2; v.supported=true; v.phase=9;
        progress.constructed(1); progress.observe(v);
        v.logic_rate=k; v.phase=10;
        for (unsigned i=1;i<=300*k;++i) {
            v.phase=i==300*k ? 11 : 10; v.countdown_ms=5000-i*(1000.0/(60*k)); progress.observe(v);
            if(i==1)assert(progress.snapshot(1).state==core::GameplayState::advancing && progress.snapshot(1).tick==1);
            if(i==k) {
                v.paused=true; progress.observe(v);
                assert(progress.snapshot(1).state==core::GameplayState::paused && progress.snapshot(1).countdown_tick==k);
                v.paused=false;
            }
        }
        assert(progress.snapshot(1).countdown_tick==300*k && progress.snapshot(1).race_tick==0);
        for (unsigned i=1;i<=60*k;++i) {v.elapsed_ms=i*(1000.0/(60*k)); progress.observe(v);}
        const auto p=progress.snapshot(1);
        assert(p.state==core::GameplayState::advancing && p.race_tick==60*k && std::abs(p.elapsed_ms-1000)<1e-9);
        v.paused=true; progress.observe(v); assert(progress.snapshot(1).state==core::GameplayState::paused);
        assert(progress.snapshot(1).race_tick==60*k);
        v.paused=false; v.elapsed_ms+=(1000.0/(60*k)); progress.observe(v);
        assert(progress.snapshot(1).state==core::GameplayState::advancing && progress.snapshot(1).race_tick==60*k+1);
        auto skipped=progress;
        auto skipped_value=v; skipped_value.elapsed_ms+=2*(1000.0/(60*k)); skipped.observe(skipped_value);
        assert(skipped.snapshot(1).state==core::GameplayState::invalid && std::string(skipped.snapshot(1).reason)=="non_unit_step");
        v.logic_rate=k%4+1; progress.observe(v);
        assert(progress.snapshot(1).state==core::GameplayState::invalid && std::string(progress.snapshot(1).reason)=="rate_changed");
        std::ostringstream csv; core::write_race_telemetry(csv,p,s,1);
        assert(csv.str().starts_with("1,1,"+std::to_string(k)+","));
        if (k==1) {
            std::ostringstream x1; core::write_gameplay_progress(x1,p);
            assert(x1.str()==" gameplay_schema=1 game_contract=solo_fixed_v1 game_run=1 game_state=advancing game_reason=unit_step game_stage=racing game_start_observed=1 game_phase=11 game_tick=360 game_countdown_tick=300 game_race_tick=60 game_countdown_ms=0 game_elapsed_ms=1000 game_config=0:0:0:0:0:0:0");
        }
        // Actual binary32 applied milliseconds accumulate in the guest's double timer.
        core::RaceGameplayProgress float_clock;
        v={}; v.object=1; v.controller=2; v.supported=true; v.phase=9;
        float_clock.constructed(1); float_clock.observe(v);
        const float seconds=(1.0f/60.0f)*(1.0f/float(k)),delta=seconds*1000.0f;
        v.logic_rate=k;
        for (unsigned i=1;i<=300*k;++i) {
            v.phase=i==300*k ? 11 : 10;
            v.countdown_ms=std::max(0.0,v.countdown_ms-double(delta)); float_clock.observe(v);
            assert(float_clock.snapshot(1).state==core::GameplayState::advancing);
        }
        for (unsigned i=1;i<=600*k;++i) {
            v.elapsed_ms+=delta; float_clock.observe(v);
            assert(float_clock.snapshot(1).state==core::GameplayState::advancing);
        }
        assert(float_clock.snapshot(1).countdown_tick==300*k && float_clock.snapshot(1).race_tick==600*k);
    }
    for (unsigned k:{0u,5u,UINT32_MAX}) {
        core::RaceGameplayProgress invalid_rate;
        core::GameplayObservation v; v.object=1; v.controller=2; v.supported=true; v.phase=9;
        invalid_rate.constructed(1); invalid_rate.observe(v);
        v.phase=10; v.logic_rate=k; invalid_rate.observe(v);
        assert(invalid_rate.snapshot(1).state==core::GameplayState::invalid && std::string(invalid_rate.snapshot(1).reason)=="invalid_rate");
    }
    core::RaceGameplayProgress no_defer;
    core::GameplayObservation v; v.object=1; v.controller=2; v.supported=true; v.phase=8;
    no_defer.constructed(1); no_defer.observe(v);
    v.logic_rate=2; v.phase=10; no_defer.observe(v);
    assert(no_defer.snapshot(1).state==core::GameplayState::invalid);
    std::puts("race telemetry / integer rate progress: ok");
}
