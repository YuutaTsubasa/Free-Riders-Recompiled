// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../diagnostics.h"
#include <string>
#include "state.h"
#include "texture.h"
#include "commands.h"
#include <charconv>
#include <cstdlib>
#include <cstdio>
#include <intrin.h>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace core::live {
enum L4 : uint32_t {
    l4_page_index=1, l4_owner_index=2, l4_generation=4, l4_index_map=8,
    l4_inputs_arena=16, l4_compiled_ref=32, l4_scratch=64, l4_pump=128, l4_phases=256,
    l4_all=511
};
inline uint32_t l4_flags(std::string_view value) {
    if(value=="all")return l4_all;
    if(value=="none")return 0;
    constexpr std::array names{"page_index","owner_index","generation","index_map","inputs_arena","compiled_ref","scratch","pump","phases"};
    uint32_t flags=0;
    do {
        const auto comma=value.find(',');const auto name=value.substr(0,comma);
        const auto found=std::find(names.begin(),names.end(),name);
        if(found==names.end())throw std::runtime_error("CORE_LIVE_L4 requires all, none, or page_index,owner_index,generation,index_map,inputs_arena,compiled_ref,scratch,pump,phases");
        flags|=1u<<unsigned(found-names.begin());
        if(comma==value.npos)break;
        value.remove_prefix(comma+1);
    } while(true);
    return flags;
}
struct L4Config {uint32_t flags=l4_all;bool check=false;double slow_frame_ms=8.33;};
inline L4Config parse_l4(std::string_view flags,std::string_view check,std::string_view slow) {
    L4Config c;c.flags=l4_flags(flags);
    require(check=="0" || check=="1","CORE_LIVE_L4_CHECK requires 0 or 1");c.check=check=="1";
    const auto [end,error]=std::from_chars(slow.data(),slow.data()+slow.size(),c.slow_frame_ms);
    require(error==std::errc{} && end==slow.data()+slow.size() && std::isfinite(c.slow_frame_ms) && c.slow_frame_ms>0,"CORE_LIVE_SLOW_FRAME_MS requires a positive finite number");
    return c;
}
inline const L4Config& l4_config() {
    static const auto config=[] {
        const auto env=[](const char* name,const char* fallback){const char* s=std::getenv(name);return std::string_view(s?s:fallback);};
        return parse_l4(env("CORE_LIVE_L4","all"),env("CORE_LIVE_L4_CHECK","0"),env("CORE_LIVE_SLOW_FRAME_MS","8.33"));
    }();
    return config;
}

template<class Entry> struct TextureIndex {
    static constexpr uint32_t arena_bytes=512u<<20,page_count=arena_bytes/4096;
    std::vector<std::vector<Entry*>> texture_pages;
    std::array<uint64_t,2048> occupied{};
    std::unordered_map<uint32_t,std::vector<Entry*>> owners;
    template<class F> static void pages(uint32_t address,uint32_t length,F visit) {
        const auto end=std::min(uint64_t(address)+length,uint64_t(arena_bytes));
        if(!length || address>=end)return;
        for(uint32_t page=address/4096;page<=(end-1)/4096;++page)visit(page);
    }
    void add_owner(Entry& e,uint32_t owner) {owners[owner].push_back(&e);}
    void insert(Entry& e,bool page_index,bool owner_index) {
        if(page_index) {
            if(texture_pages.empty())texture_pages.resize(page_count);
            for(auto source:e.sources)pages(source.range.address,source.range.length,[&](uint32_t page) {
                auto& entries=texture_pages[page];
                if(std::find(entries.begin(),entries.end(),&e)==entries.end())entries.push_back(&e);
                occupied[page/64]|=uint64_t(1)<<(page%64);
            });
        }
        if(owner_index)for(auto owner:e.owners)add_owner(e,owner);
    }
    void erase(Entry& e,bool page_index,bool owner_index) {
        if(page_index)for(auto source:e.sources)pages(source.range.address,source.range.length,[&](uint32_t page) {
            auto& entries=texture_pages[page];std::erase(entries,&e);
            if(entries.empty())occupied[page/64]&=~(uint64_t(1)<<(page%64));
        });
        if(owner_index)for(auto owner:e.owners) {
            auto i=owners.find(owner);require(i!=owners.end(),"L4 missing owner index");
            std::erase(i->second,&e);if(i->second.empty())owners.erase(i);
        }
    }
    static void sort(std::vector<Entry*>& entries) {
        std::sort(entries.begin(),entries.end(),[](auto* a,auto* b){return a->key<b->key;});
        entries.erase(std::unique(entries.begin(),entries.end()),entries.end());
    }
    void candidates(uint32_t address,uint32_t length,std::vector<Entry*>& out) const {
        out.clear();const auto end=std::min(uint64_t(address)+length,uint64_t(arena_bytes));
        if(!length || address>=end)return;
        const auto first=address/4096,last=uint32_t((end-1)/4096);
        // Whole-arena invalidations inspect 2048 bitmap words, never 131072 empty vectors.
        for(uint32_t word=first/64;word<=last/64;++word) {
            auto bits=occupied[word];
            if(word==first/64)bits&=UINT64_MAX<<(first%64);
            if(word==last/64)bits&=UINT64_MAX>>(63-last%64);
            while(bits) {
                const auto page=word*64+uint32_t(std::countr_zero(bits));bits&=bits-1;
                const auto& entries=texture_pages[page];out.insert(out.end(),entries.begin(),entries.end());
            }
        }
        sort(out);
    }
    void owned(uint32_t owner,std::vector<Entry*>& out) const {
        out.clear();if(auto i=owners.find(owner);i!=owners.end())out=i->second;sort(out);
    }
    template<class Cache> void validate(const Cache& cache,bool page_index,bool owner_index) const {
        std::unordered_set<const Entry*> live_entries;
        for(const auto& [key,e]:cache)live_entries.insert(&e);
        const auto live=[&](const Entry* e){require(live_entries.contains(e),"L4 index points outside texture cache");};
        if(page_index)for(uint32_t page=0;page<page_count;++page) {
            const bool present=!texture_pages.empty() && !texture_pages[page].empty();
            require(bool(occupied[page/64]&(uint64_t(1)<<(page%64)))==present,"L4 texture bitmap mismatch");
            if(!present)continue;
            const auto& entries=texture_pages[page];
            for(auto* e:entries) {
                live(e);require(std::count(entries.begin(),entries.end(),e)==1,"L4 duplicate texture page");
                require(std::any_of(e->sources.begin(),e->sources.end(),[&](auto s){return s.range.overlaps(page*4096,4096);}),"L4 spurious texture page");
            }
        }
        if(owner_index)for(const auto& [owner,entries]:owners)for(auto* e:entries) {
            live(e);require(e->owners.contains(owner) && std::count(entries.begin(),entries.end(),e)==1,"L4 spurious texture owner");
        }
        for(const auto& [key,e]:cache) {
            require(key==e.key,"L4 texture key mismatch");
            if(page_index)for(auto s:e.sources)pages(s.range.address,s.range.length,[&](uint32_t page) {
                require(!texture_pages.empty() && std::count(texture_pages[page].begin(),texture_pages[page].end(),&e)==1,"L4 missing texture page");
            });
            if(owner_index)for(auto owner:e.owners) {
                const auto i=owners.find(owner);require(i!=owners.end() && std::count(i->second.begin(),i->second.end(),&e)==1,"L4 missing texture owner");
            }
        }
    }
};
struct IndexEntry {uint32_t address,length,width;};
struct IndexRanges {
    std::map<uint32_t,IndexEntry> entries;
    const IndexEntry* last{};
    static bool contains(IndexEntry e,uint32_t address,uint32_t length,uint32_t width) {
        return e.width==width && e.address<=address && uint64_t(e.address)+e.length>=uint64_t(address)+length;
    }
    bool hit(uint32_t address,uint32_t length,uint32_t width) {
        if(last && contains(*last,address,length,width))return true;
        auto i=entries.upper_bound(address);if(i==entries.begin())return false;
        --i;if(!contains(i->second,address,length,width))return false;last=&i->second;return true;
    }
    void erase(uint32_t address,uint32_t length) {
        auto i=entries.lower_bound(address);
        if(i!=entries.begin()){auto before=std::prev(i);if(uint64_t(before->first)+before->second.length>address)i=before;}
        while(i!=entries.end() && i->first<uint64_t(address)+length) {
            if(uint64_t(i->first)+i->second.length>address){if(last==&i->second)last=nullptr;i=entries.erase(i);}else ++i;
        }
    }
    void insert(IndexEntry e) {erase(e.address,e.length);auto i=entries.insert_or_assign(e.address,e).first;last=&i->second;}
};
struct InputArena {
    struct InputSpan {uint32_t address;size_t offset,length;};
    std::vector<std::byte> input_bytes;
    std::vector<InputSpan> spans;
    void put(uint32_t address,std::span<const std::byte> bytes) {
        const InputSpan span{address,input_bytes.size(),bytes.size()};input_bytes.insert(input_bytes.end(),bytes.begin(),bytes.end());
        auto i=std::lower_bound(spans.begin(),spans.end(),address,[](auto s,uint32_t a){return s.address<a;});
        if(i!=spans.end() && i->address==address)*i=span;else spans.insert(i,span);
    }
    std::span<const std::byte> input(uint32_t address,uint32_t length) const {
        auto i=std::upper_bound(spans.begin(),spans.end(),address,[](uint32_t a,auto s){return a<s.address;});
        while(i!=spans.begin()) {
            --i;if(uint64_t(address)+length<=uint64_t(i->address)+i->length)return std::span(input_bytes).subspan(i->offset+address-i->address,length);
        }
        throw std::runtime_error("live recorded input missing");
    }
    void clear() {input_bytes.clear();spans.clear();}
};
inline void convert_topology_in_place(uint32_t primitive,std::vector<uint32_t>& order) {
    const auto count=order.size();
    // Expand backwards so unread vertices survive; quads retain the old incomplete-tail rule.
    if(primitive==5) {
        if(count<3){order.clear();return;}
        order.resize((count-2)*3);
        for(size_t i=count-2;i>0;--i){const auto a=order[i],b=order[i+1];order[(i-1)*3]=order[0];order[(i-1)*3+1]=a;order[(i-1)*3+2]=b;}
    } else {
        require(primitive==13,"topology has no index conversion");order.resize(count/4*6);
        for(size_t i=count/4;i>0;--i){const auto at=(i-1)*4,to=(i-1)*6;const auto a=order[at],b=order[at+1],c=order[at+2],d=order[at+3];
            order[to]=a;order[to+1]=b;order[to+2]=c;order[to+3]=a;order[to+4]=c;order[to+5]=d;}
    }
}
template<class Binding> bool binding_current(const Binding& b,const FetchWords& words,uint32_t owner,uint64_t generation,uint64_t frame,uint32_t format) {
    return b.generation==generation && b.words==words && b.owner==owner && !((!b.texture || format==2 || format==12) && b.frame!=frame);
}

enum class Phase : unsigned {decode,invalidate,mirror,draw_key,shaders,constants,bind,fetches,index,submit,resolve,clear,none};
inline constexpr std::array phase_names{"decode","invalidate","mirror","draw_key","shaders","constants","bind","fetches","index","submit","resolve","clear"};
struct PhaseClock {
    bool enabled;
    std::array<uint64_t,12> ticks{};
    Phase active=Phase::none;
    uint64_t boundary{},start_tsc{};
    std::chrono::steady_clock::time_point start;
    explicit PhaseClock(bool enabled):enabled(enabled) {if(enabled){start=std::chrono::steady_clock::now();start_tsc=__rdtsc();}}
    void set(Phase next) {
        if(!enabled || active==next)return;
        const auto now=__rdtsc();if(active!=Phase::none)ticks[unsigned(active)]+=now-boundary;boundary=now;active=next;
    }
    void timing(Timing& t) {
        if(!enabled)return;
        require(active==Phase::none,"L4 phase scope crosses frame");
        const auto now=std::chrono::steady_clock::now();const auto tsc=__rdtsc();
        const double ratio=tsc>start_tsc?std::chrono::duration<double,std::milli>(now-start).count()/double(tsc-start_tsc):0;
        for(size_t i=0;i<ticks.size();++i)t.phases_ms[i]=double(ticks[i])*ratio;
        t.targets.texture_bind_ms=t.phases_ms[unsigned(Phase::bind)];ticks={};start=now;start_tsc=tsc;
    }
};
struct PhaseScope {
    PhaseClock& clock;Phase previous;
    PhaseScope(PhaseClock& clock,Phase phase):clock(clock),previous(clock.active) {clock.set(phase);}
    void set(Phase phase) {clock.set(phase);}
    ~PhaseScope() {clock.set(previous);}
};
inline void finish_phases(Timing& t) {
    t.ph_other_ms=t.render_ms;
    for(auto ms:t.phases_ms)t.ph_other_ms-=ms;
}
inline bool slow_frame_due(uint64_t count) {return count<=64 || count%50==0;}
// One queued line: the render thread must never wait for stderr (see diagnostics.cpp).
inline void log_slow_frame(const Timing& t) {
    std::string line;
    const auto add=[&line](const char* format,auto... values) {
        char text[512];const int size=std::snprintf(text,sizeof(text),format,values...);
        if(size>0)line.append(text,(std::min)(size_t(size),sizeof(text)-1));
    };
    add("LIVE slow_frame frame=%llu render_ms=%.6f draws=%llu",t.frame,t.render_ms,t.draws_submitted);
    for(size_t i=0;i<phase_names.size();++i)add(" ph_%s_ms=%.6f",phase_names[i],t.phases_ms[i]);
    add(" ph_other_ms=%.6f pso_misses=%llu uploads=%llu invalidations=%llu conflict_stalls=%llu readiness_wait_ms=%.6f",
        t.ph_other_ms,t.pso_misses,t.textures.uploads,t.textures.invalidations,t.conflict_stalls,t.targets.readiness_wait_ms);
    add(" record_ms=%.6f rec_bytes_dirty=%llu rec_flushes=%llu rec_wakeups=%llu",t.record_ms,t.recording.rec_bytes_dirty,t.recording.rec_flushes,t.recording.rec_wakeups);
    add(" rec_writer_pages_cleared=%llu rec_stream_grows=%llu",t.recording.rec_writer_pages_cleared,t.recording.rec_stream_grows);
    add(" tex_new=%llu tex_new_bytes=%llu tex_stale_kept=%llu tex_stale_changed=%llu",t.texture_work.tex_new,t.texture_work.tex_new_bytes,t.texture_work.tex_stale_kept,t.texture_work.tex_stale_changed);
    if(t.l4b_active) {
        const auto& c=t.compilation;
        add(" skipped=%llu pso_compile_ms=%.6f library_hits=%llu unlisted=%llu waits=[",t.draws_skipped_not_ready+c.blits_skipped_not_ready,c.pso_compile_ms,c.pso_library_hits,c.pso_unlisted);
        for(size_t i=0;i<t.compile_waits.size();++i){const auto& w=t.compile_waits[i];add("%s(%s,%s,%.6f)",i?",":"",w.kind.c_str(),w.key.c_str(),w.ms);}
        line+=']';
    }
    core::diagnostic_log("%s\n",line.c_str());
}
}
