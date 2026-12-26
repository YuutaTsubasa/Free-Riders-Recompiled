// SPDX-License-Identifier: GPL-3.0-or-later
#include "func_census.h"
#include "diagnostics.h"
#include "logic_rate_guard.h"
#include <array>
#include <atomic>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>

namespace core::census {
namespace {
constexpr auto relaxed=std::memory_order_relaxed;
static_assert(std::atomic<uint64_t>::is_always_lock_free && std::atomic<bool>::is_always_lock_free);
struct Slot {
    const char* name{};
    uint32_t address{};
    bool has_address=false;
    std::atomic<uint64_t> calls{},steps_hit{},frames_hit{},last_frame{},max_calls{};
    // shortcut: 32-bit step and per-step call count; widen if one race can exceed UINT32_MAX of either.
    std::atomic<uint64_t> last_step_calls{};
};
std::array<Slot,capacity> slots;
unsigned registered=0;
std::mutex control;
// A single flag instead of a reader count: a shared counter written on every guest call would contend
// across guest threads. A hit that races a boundary may land in the neighbouring step or race.
std::atomic<bool> counting{false};
std::atomic<bool> pending_frame{false};
Race current;
uint64_t race_index=0,step_id=0,frame_id=1,total_frames=0;
bool advancing=false,initialized=false,stopped=false;
std::ofstream output;
constexpr const char* header="race_index,course,kind,variant,mode,rate,total_steps,total_frames,name,address,calls,steps_hit,frames_hit,max_calls_in_one_step";

// hit() never waits for a boundary or takes a lock.
void close() {counting.store(false,relaxed);}
void open() {counting.store(advancing,relaxed);}
void initialize() {
    if(initialized)return;
    initialized=true;
    const char* path=std::getenv("CORE_FUNC_CENSUS");
    if(!path || !*path)return;
    std::ifstream existing(path,std::ios::binary);
    std::string line;
    bool has_header=false;
    if(std::getline(existing,line)) {
        if(!line.empty() && line.back()=='\r')line.pop_back();
        if(line!=header)throw std::runtime_error("CORE_FUNC_CENSUS CSV header mismatch");
        has_header=true;
        while(std::getline(existing,line)) {
            if(existing.eof())throw std::runtime_error("CORE_FUNC_CENSUS incomplete final CSV row");
            uint64_t index=0;
            const auto parsed=std::from_chars(line.data(),line.data()+line.size(),index);
            if(parsed.ec!=std::errc{} || parsed.ptr==line.data()+line.size() || *parsed.ptr!=',')
                throw std::runtime_error("CORE_FUNC_CENSUS invalid existing race index");
            if(index>race_index)race_index=index;
        }
    }
    output.open(path,std::ios::binary|std::ios::app);
    if(!has_header)output<<header<<'\n';
    output.flush();
    if(!output)throw std::runtime_error("cannot write CORE_FUNC_CENSUS CSV");
    if(std::atexit(shutdown))throw std::runtime_error("cannot register CORE_FUNC_CENSUS exit flush");
}
void finish() {
    if(!current.object)return;
    unsigned rows=0;
    for(unsigned i=0;i<registered;++i) {
        auto& s=slots[i];
        const auto calls=s.calls.load(relaxed);
        if(!calls)continue;
        // A partial final frame has calls/steps, but never reached the guest Present boundary.
        const auto frames=s.frames_hit.load(relaxed)-(pending_frame.load(relaxed) && s.last_frame.load(relaxed)==frame_id);
        output<<race_index<<','<<current.course<<','<<current.kind<<','<<current.variant<<','<<current.mode<<','
            <<current.rate<<','<<step_id<<','<<total_frames<<','<<s.name<<',';
        if(s.has_address)output<<"0x"<<std::hex<<std::uppercase<<std::setw(8)<<std::setfill('0')<<s.address<<std::dec;
        output<<','<<calls<<','<<s.steps_hit.load(relaxed)<<','<<frames<<','<<s.max_calls.load(relaxed)<<'\n';
        ++rows;
    }
    output.flush();
    if(!output)throw std::runtime_error("CORE_FUNC_CENSUS race write failed");
    diagnostic_log("FUNC_CENSUS race=%llu course=%u kind=%u variant=%u mode=%u rate=%u steps=%llu frames=%llu rows=%u\n",
        race_index,current.course,current.kind,current.variant,current.mode,current.rate,step_id,total_frames,rows);
    for(unsigned i=0;i<registered;++i) {
        auto& s=slots[i];
        s.calls.store(0,relaxed);s.steps_hit.store(0,relaxed);s.frames_hit.store(0,relaxed);
        s.last_frame.store(0,relaxed);s.last_step_calls.store(0,relaxed);s.max_calls.store(0,relaxed);
    }
    current={};step_id=0;frame_id=1;total_frames=0;pending_frame.store(false,relaxed);
}
}
unsigned register_function(const char* name) {
    std::lock_guard lock(control);
    if(registered==capacity)throw std::runtime_error("CORE_FUNC_CENSUS slot capacity exceeded");
    auto& s=slots[registered];s.name=name;
    const std::string_view text(name);
    const auto suffix=text.substr(text.find_last_of('_')+1);
    uint32_t address=0;
    const auto parsed=std::from_chars(suffix.data(),suffix.data()+suffix.size(),address,16);
    s.has_address=parsed.ec==std::errc{} && parsed.ptr==suffix.data()+suffix.size();
    if(s.has_address)s.address=address;
    return registered++;
}
void hit(unsigned slot) noexcept {
    if(!counting.load(relaxed))return;
    {
        auto& s=slots[slot];
        s.calls.fetch_add(1,relaxed);
        auto previous=s.last_step_calls.load(relaxed);
        uint64_t count;
        do {
            count=(previous>>32)==step_id ? uint32_t(previous)+uint64_t{1} : 1;
            if(count>UINT32_MAX)count=UINT32_MAX;
        } while(!s.last_step_calls.compare_exchange_weak(previous,(step_id<<32)|count,relaxed));
        if((previous>>32)!=step_id)s.steps_hit.fetch_add(1,relaxed);
        auto maximum=s.max_calls.load(relaxed);
        while(maximum<count && !s.max_calls.compare_exchange_weak(maximum,count,relaxed)){}
        if(s.last_frame.exchange(frame_id,relaxed)!=frame_id)s.frames_hit.fetch_add(1,relaxed);
        if(!pending_frame.load(relaxed))pending_frame.store(true,relaxed);
    }
}
void step(const Race& race,bool count) {
    std::lock_guard lock(control);close();
    if(stopped)return;
    initialize();
    advancing=count && race.object && race.rate>1 && output.is_open();
    if(advancing) {
        if(current.object && current.object!=race.object)finish();
        if(!current.object) {current=race;++race_index;}
        if(step_id==UINT32_MAX)throw std::runtime_error("CORE_FUNC_CENSUS step capacity exceeded");
        ++step_id;pending_frame.store(true,relaxed);
    }
    open();
}
void present() {
    std::lock_guard lock(control);close();
    const bool pending=pending_frame.exchange(false,relaxed);
    if(current.object && (advancing || pending)) {++total_frames;++frame_id;}
    open();
}
void finish_race() {
    std::lock_guard lock(control);close();advancing=false;finish();
}
void shutdown() noexcept {
    try {
        std::lock_guard lock(control);close();advancing=false;stopped=true;finish();
    } catch(const std::exception& error) {
        std::fprintf(stderr,"FUNC_CENSUS exit flush failed: %s\n",error.what());
    }
}
}

#ifdef CORE_FUNC_CENSUS
void core::logic_rate_guard(uint32_t pc,const char* message) {
    if(!std::string_view(message).starts_with("logic-rate"))unsupported(pc,message);
    static std::mutex mutex;
    static std::set<uint32_t> reported;
    std::lock_guard lock(mutex);
    if(reported.insert(pc).second)diagnostic_log("FUNC_CENSUS guard pc=0x%08X %s; continuing\n",pc,message);
}
#endif
