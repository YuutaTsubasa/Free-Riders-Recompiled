// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "race_progress.h"
#include <bit>
#include <optional>

namespace core {
struct RaceTelemetry {
    const char* issue = "rider_manager";
    uint32_t rider = 0, record = 0, lap = 0, lap_max = 0, lap_target = 0, rings = 0, rank = 0;
    bool valid = false, finished = false;
    double finish_ms = 0;
    std::array<double,3> position{};
    std::array<double,98> lap_times{};
    unsigned lap_count = 0;
};

// Called only after the completion barriers and after writing the final sample.
inline const char* race_telemetry_stop(const GameplayProgress& p,const RaceTelemetry& s) {
    if (!p.start_observed || p.stage!=GameplayStage::racing) return nullptr;
    if (s.valid && s.finished) return "measurement-complete";
    return p.state==GameplayState::advancing ? nullptr : "race-window-interrupted";
}

// Read returns nullopt for uncommitted/overflowing ranges; no guest calls or writes.
template<class Read> RaceTelemetry read_race_telemetry(uint32_t object, Read read) {
    RaceTelemetry s;
    const auto word=[&](uint32_t address) { return uint32_t(read(address,4).value_or(0)); };
    const auto range=[&](uint32_t address,uint32_t bytes) {
        return address && !(address&3) && uint64_t(address)+bytes<=0x100000000ull && read(address,bytes).has_value();
    };
    const uint32_t manager=word(0x83E52FDC);
    if (!range(manager,44)) return s;
    const uint32_t begin=word(manager+36),end=word(manager+40);
    if (end<=begin || (end-begin)%4 || (end-begin)/4>word(manager+20) || !range(begin,end-begin)) {
        s.issue="rider_list"; return s;
    }
    s.rider=word(begin);
    const uint32_t aggregates=word(0x83E52F84);
    if (!range(s.rider,3328) || !range(aggregates,12) || !range(object,160)) {
        s.issue="rider_or_aggregates"; return s;
    }
    const uint32_t first=word(aggregates+4),last=word(aggregates+8),index=word(s.rider+3324);
    if (last<first || (last-first)%4 || index>=(last-first)/4 || !range(first,last-first)) {
        s.issue="aggregate_list"; return s;
    }
    const uint32_t aggregate=word(first+index*4);
    if (!range(aggregate,84) || word(aggregate)!=0x821A4CE4) { s.issue="solo_aggregate"; return s; }
    s.record=word(aggregate+76);
    if (!range(s.record,880) || uint64_t(s.record)+880!=word(aggregate+80) || word(s.record)!=word(s.rider+2460)) {
        s.issue="rider_record"; return s;
    }
    for (unsigned i=0;i<3;++i) {
        s.position[i]=std::bit_cast<float>(word(s.rider+288+i*4));
        if (!std::isfinite(s.position[i])) { s.issue="position"; return s; }
    }
    s.lap=word(s.record+844); s.lap_max=word(s.record+852); s.lap_target=word(object+148);
    s.rings=word(s.rider+2180); s.rank=word(s.record+856)+1;
    if (!s.lap_target || s.lap_target>s.lap_times.size() || s.lap_max>s.lap_target+1 ||
        s.lap>s.lap_max || s.rings>999 || !s.rank || s.rank>(end-begin)/4) {
        s.issue="record_values"; return s;
    }
    // 8225CC54 stores cumulative crossing times at record[lap*8], starting with lap 2.
    s.lap_count=s.lap_max>1 ? s.lap_max-1 : 0;
    double previous=0;
    for (unsigned i=0;i<s.lap_count;++i) {
        const auto bits=read(s.record+(i+2)*8,8);
        if (!bits) { s.issue="lap_times"; return s; }
        const double time=std::bit_cast<double>(*bits);
        if (!std::isfinite(time) || time<previous) { s.issue="lap_times"; return s; }
        s.lap_times[i]=time-previous; previous=time;
    }
    // 8225CE38 snapshots +808 before 82280E68 sets the rider's finish bit.
    s.finished=(word(s.rider+2208)&0x4000) && s.lap>s.lap_target;
    if (s.finished) {
        const auto bits=read(s.record+808,8);
        if (!bits) { s.issue="finish_time"; return s; }
        s.finish_ms=std::bit_cast<double>(*bits);
        if (!std::isfinite(s.finish_ms) || s.finish_ms<=0 || s.lap_count!=s.lap_target) {
            s.issue="finish_time"; return s;
        }
        s.rings=word(s.rider+2184);
        if (s.rings>999) { s.issue="finish_rings"; return s; }
    }
    s.valid=true; s.issue="ok"; return s;
}

inline void write_race_telemetry_header(std::ostream& out) {
    out<<"schema,run,logic_rate,step,race_step,phase,state,reason,timeline_ms,game_ms,countdown_ms,wall_s,config,rider,record,valid,issue,x,y,z,lap_raw,lap_max,lap_target,rings,rank,finished,finish_ms,lap_times_ms\n";
}
inline void write_race_telemetry(std::ostream& out,const GameplayProgress& p,const RaceTelemetry& s,double wall_s) {
    const auto precision=out.precision(17);
    out<<"1,"<<p.run<<','<<p.logic_rate<<','<<p.tick<<','<<p.race_tick<<','<<p.phase<<','
        <<gameplay_state_name(p.state)<<','<<p.reason<<','<<(p.stage==GameplayStage::countdown ? -p.countdown_ms : p.elapsed_ms)
        <<','<<p.elapsed_ms<<','<<p.countdown_ms<<','<<wall_s<<',';
    for (unsigned i=0;i<p.config.size();++i) out<<(i ? ":" : "")<<p.config[i];
    out<<','<<s.rider<<','<<s.record<<','<<s.valid<<','<<s.issue;
    if (s.valid) {
        for (auto v:s.position) out<<','<<v;
        out<<','<<s.lap<<','<<s.lap_max<<','<<s.lap_target<<','<<s.rings<<','<<s.rank<<','<<s.finished<<',';
        if (s.finished) out<<s.finish_ms;
        out<<',';
        for (unsigned i=0;i<s.lap_count;++i) out<<(i ? "|" : "")<<s.lap_times[i];
    } else out<<",,,,,,,,,,,";
    out<<'\n'; out.precision(precision);
}
}
