// SPDX-License-Identifier: GPL-3.0-or-later
#include "probe.h"
#if CORE_CAPTURE_MODE >= 2
#include "../diagnostics.h"
#include <algorithm>
#include <bit>
#include <cstring>
#include <cstdio>
#include <stdexcept>

namespace core::capture {
thread_local const Probe* Probe::host_draw_=nullptr;
Probe::HostDraw::HostDraw(const Probe* probe):previous(host_draw_) { host_draw_=probe; }
Probe::HostDraw::~HostDraw() { host_draw_=previous; }
namespace {
constexpr std::array<uint32_t,4> producers{0x82508738,0x82508890,0x825084F8,0x82504318};
constexpr std::array<const char*,5> masks{"vs","ps","render","fetch","short"};
constexpr std::array<const char*,4> volumes{"unlock","ring","up","shader"};
uint32_t word(const std::byte* data) {
    uint32_t value;std::memcpy(&value,data,4);return __builtin_bswap32(value);
}
template<class Map> auto top(const Map& map,size_t count) {
    using Entry=std::pair<typename Map::key_type,uint64_t>;
    std::vector<Entry> entries(map.begin(),map.end());
    std::sort(entries.begin(),entries.end(),[](const auto& a,const auto& b){return a.second!=b.second?a.second>b.second:a.first<b.first;});
    if(entries.size()>count)entries.resize(count);
    return entries;
}
}
bool Probe::reader(uint32_t pc) {
    switch(pc) {
    case 0x824EBB00:case 0x824EBD08:case 0x82503C78:case 0x82504318:
    case 0x824F4DC8:case 0x824F6620:case 0x824F9758:case 0x824F99B8:
    case 0x824FCE08:case 0x82502CB8:case 0x82504B88:
    case 0x824E9368:case 0x824F4750:case 0x824F8038:case 0x824F8328:
    case 0x827918B0:case 0x827AAA98:case 0x827AD510:return true;
    default:return false;
    }
}
bool Probe::probe_only_reader(uint32_t pc) {
    return reader(pc) && pc!=0x824EBB00 && pc!=0x824EBD08 && pc!=0x82503C78 && pc!=0x82504318;
}
void Probe::reader_enter(uint32_t pc,uint32_t device,std::span<std::byte> bytes) {
    std::lock_guard lock(mutex_);auto masks=load_masks(bytes);
    current_.guest_view_mismatch+=views_[device].enter(masks);++readers_[pc];store_masks(bytes,masks);
}
void Probe::reader_leave(uint32_t device,std::span<std::byte> bytes) {
    std::lock_guard lock(mutex_);auto masks=load_masks(bytes);
    current_.mask_writer_exits+=views_.at(device).leave(masks);store_masks(bytes,masks);
}
void Probe::begin_draw(std::span<std::byte> now,std::span<const std::byte> old,bool baseline,uint32_t lr,uint32_t device) {
    std::lock_guard lock(mutex_);
    ++current_.draws;baseline_=baseline;lr_=lr;claimed_.fill(false);
    if(!baseline)++current_.priming_draws;
    auto actual=load_masks(now);auto& view=views_[device];
    current_.reader_draws+=!view.readers.empty();
    const auto dirty=view.draw(actual);store_masks(now,actual);
    for(size_t i=0;i<dirty.size();++i) {
        const auto bits=std::popcount(dirty[i]);current_.bits[i]+=bits;current_.zero[i]+=!bits;
        if(i<4)++hist_[i][i==3?std::popcount(uint32_t(dirty[3])):bits];
    }
    current_.all_zero+=std::all_of(dirty.begin(),dirty.end(),[](auto mask){return mask==0;});
    auto claim=[&](size_t offset,size_t length) {
        std::fill_n(claimed_.begin()+offset,length,true);current_.record_bytes+=length;
    };
    for(unsigned stage=0;stage<2;++stage) {
        bool previous=false;
        for(unsigned i=0;i<64;++i) {
            const bool set=dirty[stage]&(UINT64_C(1)<<(63-i));
            if(set){claim((stage?6016:1920)+64*i,64);current_.commands+=!previous;}
            previous=set;
        }
    }
    // Callers rotate the low 32 fetch bits left 32 before 82508738; bit 31 is slot 0.
    current_.fetch_slots+=std::popcount(uint32_t(dirty[3]));
    for(unsigned i=0;i<32;++i)if(dirty[3]&(UINT64_C(1)<<(31-i))) {
        claim(0x480+24*i,24);++current_.commands;
    }
    // lis r4,-256 is a sign-extended 40-word mask: bools plus int constants (82504D9C).
    if(dirty[4]&(UINT64_C(1)<<56)){claim(10112,160);++current_.bool_draws;++current_.commands;}
    // +32 low 38 bits feed register window 8960, source +10680 (82504DBC).
    for(unsigned bit=0;bit<38;++bit)if(dirty[4]&(UINT64_C(1)<<bit))claim(10680+4*(37-bit),4);
    if(dirty[4]&((UINT64_C(1)<<38)-1))++current_.commands;
    for(unsigned bit=38;bit<46;++bit)if(dirty[4]&(UINT64_C(1)<<bit))claim(10832+4*(45-bit),4);
    if(dirty[4]&(((UINT64_C(1)<<8)-1)<<38))++current_.commands;
    // 825085B8 consumes six 16-byte groups starting at +10272 (82504D74).
    for(unsigned bit=49;bit<55;++bit)if(dirty[4]&(UINT64_C(1)<<bit)){claim(10272+16*(54-bit),16);++current_.commands;}
    // The upper fetch mask also selects register window 8832 (824FA0C8).
    for(unsigned bit=34;bit<55;++bit)if(dirty[3]&(UINT64_C(1)<<bit))claim(10596+4*(54-bit),4);
    if(dirty[3]&(((UINT64_C(1)<<21)-1)<<34))++current_.commands;
    std::array<bool,4> windows{};
    for(unsigned bit=0;bit<64;++bit)if(dirty[2]&(UINT64_C(1)<<bit)) {
        const auto offset=render_offset(bit);
        if(offset>=0){claim(offset,4);windows[bit<12?0:bit<17?1:bit<42?2:3]=true;}
    }
    for(bool changed:windows)current_.commands+=changed;
    if(dirty[2]&(UINT64_C(1)<<19)){claim(11992,4);++current_.commands;}
    auto changed=[&](size_t offset,size_t length) {
        if(!baseline || std::memcmp(now.data()+offset,old.data()+offset,length)){claim(offset,length);return true;}
        return false;
    };
    for(auto [offset,length]:{std::pair{12612,4},std::pair{12616,20},std::pair{12824,24},
                            std::pair{12852,16},std::pair{12868,4},std::pair{12872,4}})
        current_.commands+=changed(offset,length);
    for(unsigned s=0;s<16;++s) {
        const bool pointer=changed(12636+4*s,4),frequency=changed(12704+s,1);
        current_.commands+=pointer || frequency;
    }
    // Step-6 shadows: requested texture identity, packed scissor, shader controls,
    // and API render-state inputs used to derive the hardware words (see R0c report).
    for(auto [offset,length]:{std::pair{12720,104},std::pair{10436,8},std::pair{10942,2},std::pair{12024,36}})
        current_.commands+=changed(offset,length);
    // Dirty masks, PM4 scratch cursors, and retirement fences are control/bookkeeping (S2_SHADOW).
    for(auto [offset,length]:{std::pair{0,40},std::pair{48,12},std::pair{10908,8}})
        std::fill_n(claimed_.begin()+offset,length,true);
    ++current_.commands; // Draw command; UP payload is counted at its validated boundary.
    current_.record_bytes+=24; // Draw parameters, using the plan's fixed command size.
}
void Probe::changed_chunk(uint32_t offset,std::span<const std::byte> old,std::span<const std::byte> now) {
    std::lock_guard lock(mutex_);
    if(!baseline_)return;
    bool chunk=false;std::array<bool,16> words{};
    for(size_t i=0;i<now.size();) {
        if(old[i]==now[i] || claimed_[offset+i]){++i;continue;}
        const auto first=i;
        while(i<now.size() && old[i]!=now[i] && !claimed_[offset+i]) {
            ++misses_[uint32_t(offset+i)&~3u];words[i/4]=true;++current_.dirty_misses;++i;
        }
        chunk=true;
        if(logged_<8) {
            ++logged_;++current_.miss_examples_logged;
            const auto aligned=first&~size_t(3);
            core::diagnostic_log("S2_PROBE_MISS frame=%llu draw=%llu offset=%zu length=%zu old=0x%08X new=0x%08X lr=0x%08X\n",
                current_.frame,current_.draws,offset+first,i-first,word(old.data()+aligned),word(now.data()+aligned),lr_);
        }
    }
    current_.miss_chunks+=chunk;
    current_.miss_fields+=std::count(words.begin(),words.end(),true);
}
void Probe::producer(uint32_t pc,uint32_t lr,const std::array<uint64_t,8>& args) {
    const auto found=std::find(producers.begin(),producers.end(),pc);if(found==producers.end())return;
    std::lock_guard lock(mutex_);const bool inside=host_draw_==this;
    ++(inside?current_.inside:current_.outside)[found-producers.begin()];++callers_[{pc,lr,inside}];
    if(pc==0x825084F8)++triples_[{uint32_t(args[2]),uint32_t(args[3]),args[1]}];
}
void Probe::volume(Volume kind,uint64_t bytes,uint64_t events) {
    std::lock_guard lock(mutex_);current_.bytes[kind]+=bytes;current_.events[kind]+=events;
    current_.record_bytes+=bytes;if(kind!=up)current_.commands+=events;
}
std::vector<std::pair<std::string,double>> Probe::metrics(const Sample& s) {
    std::vector<std::pair<std::string,double>> out;
    auto field=[](auto& out,const std::string& key,double value){out.emplace_back(key,value);};
    field(out,"draws",s.draws);field(out,"priming_draws",s.priming_draws);
    for(size_t i=0;i<5;++i){field(out,std::string(masks[i])+"_bits",s.bits[i]);field(out,std::string(masks[i])+"_zero_draws",s.zero[i]);}
    field(out,"all_zero_draws",s.all_zero);field(out,"bool_draws",s.bool_draws);
    field(out,"fetch_slots",s.fetch_slots);
    field(out,"mask_writer_exits",s.mask_writer_exits);field(out,"guest_view_mismatch",s.guest_view_mismatch);field(out,"reader_draws",s.reader_draws);
    field(out,"miss_examples_logged",s.miss_examples_logged);
    field(out,"dirty_misses",s.dirty_misses);field(out,"dirty_miss_chunks",s.miss_chunks);field(out,"dirty_miss_fields",s.miss_fields);
    for(size_t i=0;i<4;++i){field(out,std::string(volumes[i])+"_bytes",s.bytes[i]);field(out,std::string(volumes[i])+"_events",s.events[i]);}
    for(size_t i=0;i<4;++i) {
        const auto prefix="producer_"+std::to_string(producers[i]);
        field(out,prefix+"_inside",s.inside[i]);field(out,prefix+"_outside",s.outside[i]);
    }
    field(out,"record_bytes",s.record_bytes);field(out,"record_commands",s.commands);
    for(size_t i=0;i<4;++i)field(out,std::string(masks[i])+"_per_draw",s.draws?double(i==3?s.fetch_slots:s.bits[i])/s.draws:0);
    field(out,"bool_per_draw",s.draws?double(s.bool_draws)/s.draws:0);
    field(out,"bytes_per_draw",s.draws?double(s.record_bytes)/s.draws:0);
    field(out,"commands_per_draw",s.draws?double(s.commands)/s.draws:0);
    field(out,"est_record_us_per_draw",s.estimate());
    return out;
}
std::string Probe::frame_fields(const Sample& s) {
    std::string out;
    for(const auto& [key,value]:metrics(s)) {
        char number[64];
        if(key.ends_with("_per_draw"))std::snprintf(number,sizeof(number),"%.6f",value);
        else std::snprintf(number,sizeof(number),"%llu",uint64_t(value));
        out+=" "+key+"="+number;
    }
    return out;
}
void Probe::end_frame() {
    std::lock_guard lock(mutex_);
    ++current_.commands; // EndFrame command.
    auto fields=frame_fields(current_);
    for(size_t kind=0;kind<4;++kind) {
        fields+=" hist_"+std::string(masks[kind])+"=";bool first=true;
        for(size_t bin=0;bin<65;++bin)if(hist_[kind][bin]) {
            if(!first)fields+=",";first=false;fields+=std::to_string(bin)+":"+std::to_string(hist_[kind][bin]);
        }
        if(first)fields+="none";
    }
    fields+=" miss_offsets=";bool first=true;
    for(auto [offset,count]:top(misses_,16)){if(!first)fields+=",";first=false;fields+=std::to_string(offset)+":"+std::to_string(count);}
    if(first)fields+="none";
    core::diagnostic_log("S2_PROBE_FRAME frame=%llu%s\n",current_.frame,fields.c_str());
    for(auto pc:producers) {
        std::map<uint32_t,uint64_t> selected;
        for(auto [key,count]:callers_)if(std::get<0>(key)==pc)selected[std::get<1>(key)]+=count;
        for(auto [lr,count]:top(selected,8))core::diagnostic_log("S2_PROBE_CALLER frame=%llu pc=0x%08X lr=0x%08X inside=%llu outside=%llu calls=%llu\n",
            current_.frame,pc,lr,callers_[{pc,lr,true}],callers_[{pc,lr,false}],count);
    }
    for(auto [key,count]:top(triples_,32))core::diagnostic_log("S2_PROBE_WORDS frame=%llu register_base=%u source=0x%08X mask=0x%016llX calls=%llu\n",
        current_.frame,std::get<0>(key),std::get<1>(key),std::get<2>(key),count);
    for(auto [pc,count]:readers_)core::diagnostic_log("S2_PROBE_READER frame=%llu pc=0x%08X entries=%llu\n",current_.frame,pc,count);
    frames_.push_back(current_);const auto frame=current_.frame+1;current_={};current_.frame=frame;
    hist_={};misses_.clear();callers_.clear();triples_.clear();readers_.clear();
}
void Probe::window(uint64_t first,uint64_t last) { std::lock_guard lock(mutex_);first_=first;last_=last; }
Probe::Sample Probe::sample() const { std::lock_guard lock(mutex_);return current_; }
void Probe::report_summary() {
    std::lock_guard lock(mutex_);
    std::vector<std::vector<double>> columns;std::vector<std::string> names;
    size_t samples=0;
    for(const auto& s:frames_)if(s.frame>first_ && s.frame<=last_) {
        size_t index=0;
        for(const auto& [key,value]:metrics(s)) {
            if(!samples){names.push_back(key);columns.emplace_back();}
            columns[index++].push_back(value);
        }
        ++samples;
    }
    std::string summary;
    for(size_t i=0;i<columns.size();++i) {
        auto& values=columns[i];std::sort(values.begin(),values.end());const size_t n=values.size();
        const double median=n%2?values[n/2]:(values[n/2-1]+values[n/2])/2;
        char value[160];std::snprintf(value,sizeof(value)," %s_median=%.6f %s_p99=%.6f",names[i].c_str(),median,names[i].c_str(),values[(99*n+99)/100-1]);summary+=value;
    }
    core::diagnostic_log("S2_PROBE first_frame=%llu last_frame=%llu samples=%zu complete=%u render_mapping=segmented%s\n",
        first_+1,last_,samples,unsigned(last_>first_ && samples==last_-first_),summary.c_str());
}
}
#endif
