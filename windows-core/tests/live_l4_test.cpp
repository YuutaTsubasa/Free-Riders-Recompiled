// SPDX-License-Identifier: GPL-3.0-or-later
#include "live/l4.h"
#include <iostream>
#include <numeric>
#include <random>
#include <set>

using namespace core::live;
#define CHECK(x) require(bool(x),#x)
template<class F> void rejects(F action) {bool threw=false;try{action();}catch(const std::runtime_error&){threw=true;}CHECK(threw);}

void switches() {
    CHECK(l4_flags("all")==l4_all && !l4_flags("none"));
    CHECK(l4_flags("pump,page_index,pump")==uint32_t(l4_pump|l4_page_index));
    CHECK(l4_flags("page_index,owner_index,generation,index_map,inputs_arena,compiled_ref,scratch,pump,phases")==l4_all);
    for(auto text:{"","typo","all,pump","none,pump",",pump","pump,","pump,,scratch"})rejects([&]{l4_flags(text);});
    const auto c=parse_l4("all","1","8.33");CHECK(c.check && c.slow_frame_ms==8.33);
    for(auto text:{"","2","true"})rejects([&]{parse_l4("all",text,"8.33");});
    for(auto text:{"","0","-1","nan","inf","8x"})rejects([&]{parse_l4("all","0",text);});
    for(uint64_t n=1;n<=200;++n)CHECK(slow_frame_due(n)==(n<=64 || n==100 || n==150 || n==200));
}
struct Entry {
    uint32_t key;
    struct Source {TextureRange range;};
    std::vector<Source> sources;
    std::set<uint32_t> owners;
};
void textures() {
    std::mt19937 random(0x4C34);TextureIndex<Entry> index;std::map<uint32_t,Entry> cache;
    std::vector<Entry*> candidates;
    const auto erase=[&](auto i){index.erase(i->second,true,true);cache.erase(i);};
    const auto insert=[&](Entry e) {
        if(auto i=cache.find(e.key);i!=cache.end())erase(i);
        const auto key=e.key;auto i=cache.emplace(key,std::move(e)).first;index.insert(i->second,true,true);
    };
    const auto invalidate=[&](uint32_t address,uint32_t length) {
        std::vector<uint32_t> expected,actual;
        for(auto& [key,e]:cache)if(std::any_of(e.sources.begin(),e.sources.end(),[&](auto s){return s.range.overlaps(address,length);}))expected.push_back(key);
        index.candidates(address,length,candidates);
        for(auto* e:candidates)if(std::any_of(e->sources.begin(),e->sources.end(),[&](auto s){return s.range.overlaps(address,length);}))actual.push_back(e->key);
        CHECK(actual==expected);
        for(auto key:actual)erase(cache.find(key));
    };
    insert({7,{{{4095,2}},{{4096,4097}}},{3,8}});
    insert({2,{{{4094,1}}},{3}});insert({5,{{{4095,0}}},{8}});
    invalidate(4096,0);CHECK(cache.size()==3);
    invalidate(4096,1);CHECK(cache.size()==2 && cache.contains(2));
    invalidate(0,512u<<20);CHECK(cache.size()==1 && cache.contains(5));
    insert({1,{{{(512u<<20)-1,1}}},{0}});invalidate((512u<<20)-1,1);CHECK(!cache.contains(1));
    for(unsigned step=0;step<10000;++step) {
        const auto key=random()%257,owner=random()%17;
        switch(random()%5) {
        case 0:case 1: {
            Entry e{key,{},{owner}};
            for(unsigned n=0,count=1+random()%4;n<count;++n) {
                uint32_t address=random()%(128u<<10),length=random()%10000;
                if(step%11==0)address=(512u<<20)-16384+random()%8192;
                if(step%13==0)length=0;
                e.sources.push_back({{address,length}});
            }
            insert(std::move(e));break;
        }
        case 2:if(auto i=cache.find(key);i!=cache.end()) {
            if(i->second.owners.insert(owner).second)index.add_owner(i->second,owner);
            CHECK(!i->second.owners.insert(owner).second);
        }break;
        case 3: {
            index.owned(owner,candidates);std::vector<uint32_t> expected,actual;
            for(auto& [k,e]:cache)if(e.owners.contains(owner))expected.push_back(k);
            for(auto* e:candidates)actual.push_back(e->key);
            CHECK(actual==expected);for(auto k:actual)erase(cache.find(k));break;
        }
        case 4:invalidate(step%113==0?0:random()%(128u<<10),step%113==0?512u<<20:random()%10000);break;
        }
        if(step%137==0)index.validate(cache,true,true);
    }
    index.validate(cache,true,true);invalidate(0,512u<<20);index.validate(cache,true,true);
    while(!cache.empty())erase(cache.begin());CHECK(index.owners.empty());
    Entry orphan{999,{{{4096,1}}},{1}};index.insert(orphan,true,true);
    rejects([&]{index.validate(cache,true,true);});index.erase(orphan,true,true);
    CHECK(std::all_of(index.occupied.begin(),index.occupied.end(),[](auto word){return !word;}));
}
void indices() {
    std::mt19937 random(0x1B34);IndexRanges index;std::vector<IndexEntry> model;
    const auto erase=[&](uint32_t address,uint32_t length) {
        index.erase(address,length);
        std::erase_if(model,[&](auto e){return uint64_t(address)+length>e.address && uint64_t(e.address)+e.length>address;});
    };
    const auto hit=[&](uint32_t address,uint32_t length,uint32_t width) {
        const bool expected=std::any_of(model.begin(),model.end(),[&](auto e){return e.width==width && e.address<=address && uint64_t(e.address)+e.length>=uint64_t(address)+length;});
        CHECK(index.hit(address,length,width)==expected);CHECK(index.hit(address,length,width)==expected);return expected;
    };
    index.insert({10,20,2});model.push_back({10,20,2});CHECK(hit(12,4,2));CHECK(!hit(12,4,4));
    erase(30,1);CHECK(hit(12,4,2));erase(20,0);CHECK(!hit(12,4,2));
    for(unsigned step=0;step<10000;++step) {
        const uint32_t address=random()%8192,length=1+random()%128,width=random()%2?2:4;
        if(step%3==0)erase(address,step%7?length:0);
        else if(!hit(address,length,width)) {
            erase(address,length);index.insert({address,length,width});model.push_back({address,length,width});
        }
        CHECK(index.entries.size()==model.size());
        for(auto e:model){auto i=index.entries.find(e.address);CHECK(i!=index.entries.end() && i->second.length==e.length && i->second.width==e.width);}
    }
    erase(0,512u<<20);CHECK(index.entries.empty() && !index.last);
}
void inputs() {
    InputArena arena;std::map<uint32_t,std::vector<std::byte>> model;std::mt19937 random(0x1A34);
    const auto put=[&](uint32_t address,std::vector<std::byte> bytes){model[address]=bytes;arena.put(address,bytes);std::fill(bytes.begin(),bytes.end(),std::byte{255});};
    const auto lookup=[&](uint32_t address,uint32_t length) {
        std::optional<std::span<const std::byte>> expected;
        for(auto i=model.rbegin();i!=model.rend();++i)if(address>=i->first && uint64_t(address)+length<=uint64_t(i->first)+i->second.size()){expected=std::span(i->second).subspan(address-i->first,length);break;}
        if(expected){const auto result=arena.input(address,length);CHECK(std::equal(result.begin(),result.end(),expected->begin(),expected->end()));}
        else rejects([&]{arena.input(address,length);});
    };
    put(100,std::vector<std::byte>(20,std::byte{1}));put(105,std::vector<std::byte>(2,std::byte{2}));
    lookup(105,2);lookup(105,10);put(105,{std::byte{3}});lookup(105,1);lookup(107,0);lookup(99,1);
    put(UINT32_MAX-2,std::vector<std::byte>(8,std::byte{4}));lookup(UINT32_MAX,4);
    for(unsigned step=0;step<10000;++step) {
        if(step%53==0){const auto capacity=arena.input_bytes.capacity();arena.clear();model.clear();CHECK(arena.input_bytes.capacity()==capacity && arena.input_bytes.empty() && arena.spans.empty());}
        const auto address=random()%1000;
        if(random()%3)put(address,std::vector<std::byte>(random()%128,std::byte(random()%255)));
        lookup(random()%1100,random()%128);
    }
}
void generation() {
    struct Binding {FetchWords words{};uint32_t owner=3,texture=7;uint64_t generation=1,frame=1;const int* resolved{};};
    Binding b;uint64_t generation=1;std::map<uint32_t,int> resolved{{4096,1}};
    b.resolved=&resolved.at(4096);
    const auto hit=[&]{return binding_current(b,b.words,3,generation,1,6);};
    const TextureRange source{4096,8192};
    const auto write=[&](uint32_t address,uint32_t length){if(source.overlaps(address,length))++generation;};
    write(16384,4);CHECK(hit());write(4096,0);CHECK(hit());write(8191,2);CHECK(!hit());
    b.generation=generation;CHECK(hit());resolved.erase(4096);++generation;CHECK(!hit());
    resolved.emplace(4096,2);++generation;b.generation=generation;b.resolved=&resolved.at(4096);CHECK(hit() && *b.resolved==2);
    ++generation;CHECK(!hit()); // Lock publication/removal also invalidates fallback bindings.
    b.generation=generation;CHECK(!binding_current(b,b.words,4,generation,1,6));
    auto words=b.words;words[3]=1;CHECK(!binding_current(b,words,3,generation,1,6));
    CHECK(!binding_current(b,b.words,3,generation,2,2));b.texture=0;CHECK(!binding_current(b,b.words,3,generation,2,6));
}
void scratch_and_phases() {
    std::vector<uint32_t> scratch;
    for(uint32_t primitive:{5u,13u})for(size_t count=0;count<150;++count) {
        scratch.resize(count);std::iota(scratch.begin(),scratch.end(),7u);
        const auto expected=convert_topology(primitive,scratch);convert_topology_in_place(primitive,scratch);CHECK(scratch==expected);
    }
    PhaseClock clock(true);
    {PhaseScope outer(clock,Phase::decode);{PhaseScope inner(clock,Phase::bind);CHECK(clock.active==Phase::bind);}CHECK(clock.active==Phase::decode);outer.set(Phase::submit);}
    CHECK(clock.active==Phase::none);Timing t;clock.timing(t);CHECK(t.targets.texture_bind_ms==t.phases_ms[unsigned(Phase::bind)]);
    CHECK(std::all_of(clock.ticks.begin(),clock.ticks.end(),[](auto tick){return !tick;}));
    t.render_ms=10;t.phases_ms={1,2,3};finish_phases(t);CHECK(t.ph_other_ms==4);
    PhaseClock disabled(false);{PhaseScope scope(disabled,Phase::decode);CHECK(disabled.active==Phase::none);}CHECK(disabled.ticks==clock.ticks);
}
int main() try {switches();textures();indices();inputs();generation();scratch_and_phases();return 0;}
catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
