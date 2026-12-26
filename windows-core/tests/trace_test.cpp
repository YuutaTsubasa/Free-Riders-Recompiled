// SPDX-License-Identifier: GPL-3.0-or-later
#include "trace/reader.h"
#include "gfx/contract/blocks.h"
#include "gfx/contract/completion.h"
#include "gfx/contract/packets.h"
#include "shaders/container.h"
#include <algorithm>
#include <fstream>
#include <functional>
#include <iostream>
#include <numeric>
#include <set>
#include <tuple>

using namespace core::trace;
namespace {
void check(bool b,const std::string& why){if(!b)throw std::runtime_error(why);}
struct Wire {uint32_t kind;uint64_t frame,sequence;Bytes p;};
Bytes shader_container(bool vertex) {
    // Same synthetic M7 containers as shader_test; no game payload or compiler.
    Bytes b(vertex?196:184);auto set=[&](size_t at,uint32_t v){sfr::shaders::store_be32(b,at,v);};
    set(0,vertex?0x102a1101:0x102a1100);set(4,160);set(8,vertex?36:24);set(16,80);set(24,36);
    set(40,vertex?36:24);set(64,1);set(80,32);set(84,28);set(88,28);
    set(160,vertex?0x12001:0x1001);set(164,0x2000);
    if(vertex){set(72,1);set(172,31u<<20);set(176,(57u<<16)|0xa88);set(180,3);set(184,0xf803e);set(192,0xe0000000);}
    else {set(172,0xf8000);set(180,0xe0000000);}return b;
}
void section(Bytes& b,size_t off,uint32_t count,uint32_t stride) {
    if(!count)return;auto at=b.size();b.resize(at+size_t(count)*stride);
    put(b,off,at,4);put(b,off+4,count,4);put(b,off+8,stride,4);put(b,off+12,uint64_t(count)*stride,4);
}
struct Fixture {
    std::vector<Wire> records;
    uint64_t next=0,base,step,seq=0,frame=1;
    uint64_t allocation=0,resource=0,cpu=0,gpu=0,resolved=0,constants=0,draw=0,vector=0,descriptor=0;
    explicit Fixture(uint64_t base=0,uint64_t step=1):base(base),step(step){}
    uint64_t def(uint32_t kind,Bytes p) {
        auto id=base+(++next)*step;put(p,0,id);put(p,8,kind,4);put(p,12,core::gfx::contract::block_schema,4);put(p,16,p.size());
        // Prefix set before sections by block().
        records.push_back({1,frame,0,std::move(p)});return id;
    }
    Bytes block(uint32_t bytes){Bytes p(bytes);put(p,24,bytes,4);return p;}
    uint64_t blob(Bytes raw) {
        auto p=block(56);put(p,32,hash(raw));section(p,40,uint32_t(raw.size()),1);std::copy(raw.begin(),raw.end(),p.begin()+56);return def(1,std::move(p));
    }
    uint64_t version(uint64_t num,uint64_t prev,uint64_t bytes,uint64_t producer) {
        auto p=block(120);put(p,32,resource);put(p,40,num);put(p,48,prev);put(p,56,bytes);put(p,72,64);put(p,80,producer);put(p,88,producer==4?4:producer?3:1,4);return def(4,std::move(p));
    }
    uint64_t packet(uint32_t kind,Bytes p) {
        put(p,0,frame);put(p,8,++seq);put(p,16,kind,4);put(p,24,0x82000000+seq*4,4);put(p,28,0x83000000,4);put(p,kind==1?120:56,base+step*1000);
        records.push_back({2,frame,seq,std::move(p)});return records.size()-1;
    }
    Bytes packet(){return Bytes(128);}
    void make(bool has_vector=true,bool has_descriptor=true,uint32_t vector_size=16,uint32_t descriptor_size=64) {
        auto p=block(80);put(p,32,1);put(p,40,1024);put(p,64,1,4);allocation=def(2,p);
        auto data=blob(Bytes(64,42));p=block(56);put(p,32,allocation);put(p,40,4,4);resource=def(3,p);
        cpu=version(1,0,data,0);gpu=version(2,cpu,0,1);resolved=version(3,gpu,0,4);
        auto surface_header=blob(Bytes(40,0x53)),texture_header=blob(Bytes(52,0x54));
        p=block(128);put(p,32,allocation);put(p,48,64);for(auto at:{56u,60u,64u,68u})put(p,at,1,4);put(p,80,1,4);
        put(p,88,0x90000200,4);put(p,92,1,4);put(p,96,surface_header);auto surface=def(16,p);
        auto target=[&](uint64_t before,uint64_t after){auto b=block(48);section(b,32,1,32);put(b,52,1,4);put(b,56,before);put(b,64,after);put(b,72,surface);return def(12,b);};
        auto clear_targets=target(cpu,gpu),draw_targets=target(gpu,gpu);
        p=block(136);put(p,32,clear_targets);auto clear=def(17,p);
        p=block(248);put(p,32,resolved);for(auto at:{88u,92u,96u,100u,136u,140u})put(p,at,1,4);put(p,128,2,4);
        put(p,168,0x90000300,4);put(p,172,1,4);put(p,176,texture_header);
        section(p,152,1,48);put(p,264,64);for(auto at:{272u,276u,280u,284u,288u})put(p,at,1,4);auto texture=def(14,p);
        auto sampler=def(15,block(104));
        p=block(48);section(p,32,1,48);put(p,48,allocation);put(p,56,0x90000000,4);put(p,60,0x82111111,4);put(p,64,64);put(p,72,0x82222222,4);auto provenance=def(13,p);
        auto ps_blob=blob(shader_container(false)),vs_blob=blob(shader_container(true));
        Bytes refl(36);put(refl,0,1,4);auto reflection=blob(refl);
        Bytes vertex_refl(80);put(vertex_refl,0,1,4);put(vertex_refl,16,1,4);put(vertex_refl,20,1,4);put(vertex_refl,24,93,4);put(vertex_refl,36,3,4);put(vertex_refl,40,57,4);put(vertex_refl,76,48,4);auto vertex_reflection=blob(vertex_refl);
        auto program=[&](uint64_t container,bool vertex) {auto b=block(80);auto bytes=shader_container(vertex);put(b,32,hash(bytes));put(b,40,vertex?0:1,4);put(b,44,1,4);put(b,48,sfr::shaders::translator_version,4);put(b,56,container);put(b,64,vertex?vertex_reflection:reflection);return def(5,b);};
        auto ps=program(ps_blob,false),vs=program(vs_blob,true);
        auto empty=blob({});p=block(56);put(p,36,12,4);put(p,40,empty);auto declaration=def(6,p);
        p=block(144);put(p,32,vs);put(p,40,ps);put(p,48,declaration);put(p,56,3,4);
        section(p,104,1,16);put(p,144,4,4);put(p,148,4,4);section(p,120,1,16);put(p,160,1,4);auto state=def(7,p);
        auto binding=def(8,block(48));auto constant_data=blob(Bytes(16,1));
        p=block(64);section(p,32,1,48);put(p,68,1,4);put(p,76,1,4);put(p,80,constant_data);put(p,96,16);put(p,104,provenance);constants=def(9,p);
        p=block(72);put(p,32,declaration);section(p,40,1,56);put(p,72,1,4);put(p,76,93,4);put(p,80,cpu);put(p,96,64);put(p,104,12,4);put(p,120,UINT32_MAX,4);auto vertices=def(10,p);
        p=block(64);put(p,32,cpu);put(p,48,64);put(p,56,2,4);def(11,p);
        if(has_vector)vector=blob(Bytes(vector_size,0x56));
        if(has_descriptor)descriptor=blob(Bytes(descriptor_size,0x64));
        p=block(192);put(p,32,gpu);put(p,40,gpu);put(p,48,resolved);put(p,56,surface);put(p,64,texture);put(p,116,1,4);put(p,136,1,4);
        put(p,160,has_vector?0x90000000:0,4);put(p,164,has_vector,4);put(p,168,vector);
        put(p,176,has_descriptor?0x90000100:0,4);put(p,180,has_descriptor,4);put(p,184,descriptor);
        section(p,144,3,16);put(p,192,3,4);put(p,200,0x80000000);put(p,208,10,4);put(p,216,has_vector?0x9000000f:0);
        put(p,224,0x10064,4);put(p,232,has_descriptor?0x90000100:0);auto resolve=def(18,p);
        p=block(136);put(p,32,1);for(auto at:{40u,44u,48u,52u,56u,60u,64u,68u,72u,76u,80u,84u,88u,92u,96u,100u,104u,108u})put(p,at,1,4);auto info=def(19,p);
        p=block(88);put(p,32,cpu);put(p,40,data);put(p,64,64);auto upload=def(20,p);
        p=block(72);put(p,32,resolved);put(p,48,64);auto readback=def(21,p);
        p=packet();put(p,32,clear_targets);put(p,40,clear);packet(2,p);
        p=packet();put(p,32,cpu);put(p,40,upload);put(p,48,data);packet(5,p);
        p=packet();put(p,32,state);put(p,40,binding);put(p,48,constants);put(p,56,vertices);put(p,72,draw_targets);put(p,84,3,4);put(p,104,1,4);draw=packet(1,p);
        p=packet();put(p,32,resolve);packet(3,p);
        auto ticket_id=base+step*2000;
        p=Bytes(96);put(p,0,ticket_id);put(p,8,resolved);put(p,16,4);put(p,24,4);put(p,32,allocation);put(p,48,64);put(p,64,1,4);put(p,88,base+step*1000);records.push_back({4,frame,0,p});
        p=packet();put(p,32,ticket_id);put(p,40,readback);packet(6,p);
        auto result_data=blob(Bytes(64,24));p=Bytes(32);put(p,0,ticket_id);put(p,8,result_data);put(p,24,1,4);records.push_back({5,0,4,p});
        p=packet();put(p,32,constants);put(p,40,9,4);put(p,48,3);packet(7,p);
        p=packet();put(p,32,info);put(p,40,resolved);packet(4,p);
        // All six completion kinds, including two immutable presentation controls.
        auto control=blob(Bytes(124));
        for(uint32_t kind=2;kind<=6;++kind) {
            p=Bytes(96);put(p,0,ticket_id+kind);put(p,16,seq);put(p,24,seq);put(p,64,kind,4);put(p,88,base+step*1000);if(kind==4 || kind==5)put(p,56,control);
            records.push_back({4,frame,0,p});p=Bytes(32);put(p,0,ticket_id+kind);put(p,24,1,4);records.push_back({5,0,seq,p});
        }
        (void)sampler;
    }
    Bytes wire() const {
        Bytes h(256);std::copy_n("S2TRACE\0",8,h.begin());for(auto [at,v]:{std::pair{8u,1u},{12u,256u},{16u,1u},{20u,core::gfx::contract::block_schema},{24u,1u},{28u,7u},{128u,sfr::shaders::translator_version},{132u,1u},{152u,1u},{156u,1u},{160u,1u},{164u,1u},{176u,1u},{180u,1u},{184u,1u},{188u,1u}})put(h,at,v,4);
        h[32]=h[64]=h[192]=1;
        Bytes body,frame_bytes;uint64_t ordinal=0,total_packets=0,total_defs=0,frames=0;Frame f{};
        auto append=[&](const Wire& r) {
            Bytes rh(48);put(rh,0,r.kind,4);put(rh,8,r.p.size());put(rh,16,r.frame);put(rh,24,r.sequence);put(rh,32,++ordinal);
            Bytes hashed(rh.begin(),rh.begin()+40);hashed.insert(hashed.end(),r.p.begin(),r.p.end());put(rh,40,hash(hashed));
            body.insert(body.end(),rh.begin(),rh.end());body.insert(body.end(),r.p.begin(),r.p.end());
            if(r.frame && r.kind!=3){frame_bytes.insert(frame_bytes.end(),rh.begin(),rh.end());frame_bytes.insert(frame_bytes.end(),r.p.begin(),r.p.end());}
        };
        auto close=[&] {
            if(!f.id)return;
            Bytes p(112);put(p,0,f.id);put(p,8,f.first);put(p,16,f.last);put(p,24,std::accumulate(std::begin(f.counts),std::end(f.counts),uint64_t(0)));put(p,32,f.definitions);put(p,40,f.snapshot_bytes);
            for(auto [kind,at]:{std::pair{1u,48u},{2u,56u},{3u,64u},{5u,72u},{6u,80u},{7u,88u}})put(p,at,f.counts[kind]);put(p,96,hash(frame_bytes));put(p,104,1,4);append({3,f.id,f.last,p});frame_bytes.clear();++frames;f={};
        };
        for(const auto& r:records) {
            if(r.frame && f.id && f.id!=r.frame)close();if(r.frame)f.id=r.frame;
            if(r.kind==1){++f.definitions;++total_defs;if(u32(r.p,8)==1)f.snapshot_bytes+=u32(r.p,44);}
            if(r.kind==2){++total_packets;++f.counts[u32(r.p,16)];if(!f.first)f.first=r.sequence;f.last=r.sequence;}
            append(r);
        }
        close();Bytes p(48);put(p,0,ordinal+1);put(p,8,frames);put(p,16,total_packets);put(p,24,total_defs);put(p,32,hash(body));put(p,40,1,4);append({6,0,0,p});
        put(h,232,ordinal);put(h,248,hash(std::span(h).first(248)));h.insert(h.end(),body.begin(),body.end());return h;
    }
};
void rejects(const Bytes& wire,const std::string& reason,uint64_t budget=256ull*1024*1024) {
    try{decode(wire,budget);}catch(const Error& e){check(std::string(e.what()).find(reason)!=std::string::npos,"wrong rejection: expected "+reason+", got "+e.what());return;}
    throw std::runtime_error("accepted corruption: "+reason);
}
void reheader(Bytes& wire){put(wire,248,hash(std::span(wire).first(248)));}
}

int main(int argc,char** argv) try {
    check(hash({})==0xef46db3751d8e999ull,"xxHash empty reference vector");
    Fixture f;f.make();auto wire=f.wire();auto t=decode(wire);
    check(t.frames().size()==1 && t.frames()[0].counts[1]==1 && t.frames()[0].counts[3]==1,"frame report counts");
    check(encode(t)==wire,"byte-exact roundtrip");check(!t.replayable(),"unverified draw must not claim successful replay");
    std::set<uint32_t> kinds;for(const auto& [id,d]:t.definitions())kinds.insert(d.kind);check(kinds.size()==21,"all block kinds");
    check(report(t).find("snapshot_bytes")!=std::string::npos && report(t).find("writer allocation=")!=std::string::npos,"report provenance");
    Fixture renumbered(100,7);renumbered.make();check(compare(t,decode(renumbered.wire())).empty(),"ID-independent comparison");
    auto complete=f;
    for(auto& r:complete.records)if(r.kind==1 && u32(r.p,8)==7) {
        auto& p=r.p;p.resize(160);std::fill(p.begin()+120,p.begin()+136,0);section(p,120,51,16);size_t at=160;
        for(uint32_t field=1;field<=48;++field)for(uint32_t index=0;index<(field==43?4u:1u);++index){put(p,at,field,4);put(p,at+4,index,4);put(p,at+8,field==30?1u:0u);at+=16;}
        put(p,16,p.size());break;
    }
    check(decode(complete.wire()).replayable(),"complete synthetic state must be eligible for offline replay");
    auto stencil=complete;
    for(auto& r:stencil.records)if(r.kind==1 && u32(r.p,8)==7) {
        auto& p=r.p;p.insert(p.begin()+160,32,0);put(p,108,3,4);put(p,116,48,4);put(p,120,192,4);put(p,16,p.size());
        for(auto [at,offset,raw]:{std::tuple{144u,10492u,0x00bc9a12u},std::tuple{160u,10496u,0x00785634u},std::tuple{176u,10548u,0xf3570a81u}}) {
            put(p,at,offset,4);put(p,at+4,4,4);put(p,at+8,raw);
        }
        break;
    }
    auto state_value=[](Fixture& fixture,uint32_t field,uint64_t value,uint32_t index=0) {
        for(auto& r:fixture.records)if(r.kind==1 && u32(r.p,8)==7)
            for(size_t at=u32(r.p,120);at<r.p.size();at+=16)if(u32(r.p,at)==field){put(r.p,at+4,index,4);put(r.p,at+8,value);return;}
        throw std::runtime_error("missing fixture state field");
    };
    state_value(stencil,12,1);state_value(stencil,45,1);
    for(auto [field,v]:{std::pair{13u,2u},{14u,1u},{15u,3u},{16u,4u},{17u,0x34u},{18u,0x56u},{19u,0x78u},
                        {20u,5u},{21u,6u},{22u,7u},{23u,4u},{46u,0x12u},{47u,0x9au},{48u,0xbcu}})state_value(stencil,field,v);
    auto stencil_trace=decode(stencil.wire());check(stencil_trace.replayable(),"two-sided stencil complete");
    check(encode(stencil_trace)==stencil.wire(),"stencil wire roundtrip");
    for(auto field:{45u,46u,47u,48u}) {
        auto changed=stencil;state_value(changed,field,field==45?0u:255u);
        check(!compare(stencil_trace,decode(changed.wire())).empty(),"independent stencil identity");
        changed=stencil;state_value(changed,field,field==45?2u:256u);rejects(changed.wire(),"out-of-range scalar");
        changed=stencil;state_value(changed,field,0,1);rejects(changed.wire(),"invalid state field index");
    }
    auto remove_state=[](Fixture& fixture,uint32_t field) {
        for(auto& r:fixture.records)if(r.kind==1 && u32(r.p,8)==7)
            for(size_t at=u32(r.p,120);at<r.p.size();at+=16)if(u32(r.p,at)==field) {
                r.p.erase(r.p.begin()+at,r.p.begin()+at+16);
                put(r.p,124,u32(r.p,124)-1,4);put(r.p,132,u32(r.p,132)-16,4);put(r.p,16,r.p.size());return;
            }
        throw std::runtime_error("missing fixture state field");
    };
    for(auto field:{45u,46u,47u,48u}) {
        auto missing=stencil;remove_state(missing,field);
        check(!decode(missing.wire()).replayable(),"incomplete two-sided stencil must block replay");
    }
    auto one_sided=stencil;state_value(one_sided,45,0);
    for(auto field:{46u,47u,48u})remove_state(one_sided,field);
    check(decode(one_sided.wire()).replayable(),"disabled two-sided stencil does not require back triplet");
    auto unknown_state=stencil;
    for(auto& r:unknown_state.records)if(r.kind==1 && u32(r.p,8)==7){put(r.p,r.p.size()-16,49,4);break;}
    rejects(unknown_state.wire(),"out-of-range scalar");
    auto change=[&](const std::function<void(Fixture&)>& mutate,const std::string& error){auto bad=f;mutate(bad);rejects(bad.wire(),error);};
    for(auto kind:{14u,16u}) {
        auto raw=f;
        for(auto& r:raw.records)if(r.kind==1) {
            if(u32(r.p,8)==18)put(r.p,136,0,4);
            if(u32(r.p,8)==kind) {
                std::fill(r.p.begin()+32,r.p.begin()+(kind==14?168:88),0);
                put(r.p,kind==14?184:104,1,4);
                if(kind==14){r.p.resize(248);put(r.p,16,248);}
            }
        }
        check(!decode(raw.wire()).replayable(),"unclassified original view remains inspectable and blocks replay");
        auto invalid=raw;for(auto& r:invalid.records)if(r.kind==1 && u32(r.p,8)==kind)put(r.p,32,1,4);
        rejects(invalid.wire(),"nonzero reserved");
        invalid=raw;for(auto& r:invalid.records)if(r.kind==1 && u32(r.p,8)==kind)put(r.p,kind==14?184:104,2,4);
        rejects(invalid.wire(),"out-of-range scalar");
        invalid=raw;for(auto& r:invalid.records)if(r.kind==1 && u32(r.p,8)==18)put(r.p,136,1,4);
        rejects(invalid.wire(),"unclassified resolve cannot be verified");
    }
    {
        auto loops=f;uint64_t pixel_reflection=0;
        for(const auto& r:loops.records)if(r.kind==1 && u32(r.p,8)==5 && u32(r.p,40)==1)pixel_reflection=u64(r.p,64);
        for(auto& r:loops.records)if(r.kind==1 && u64(r.p,0)==pixel_reflection) {
            r.p.insert(r.p.begin()+72,8,0);put(r.p,68,1,4);put(r.p,72,31,4);put(r.p,76,1,4);
            put(r.p,44,r.p.size()-56,4);put(r.p,52,r.p.size()-56,4);put(r.p,16,r.p.size());put(r.p,32,hash(std::span(r.p).subspan(56)));
        }
        decode(loops.wire());
        for(auto& r:loops.records)if(r.kind==1 && u64(r.p,0)==pixel_reflection){put(r.p,72,15,4);put(r.p,32,hash(std::span(r.p).subspan(56)));}
        rejects(loops.wire(),"reflection integer stage/slot mismatch");
        auto zero_stride=f;uint64_t vertex_reflection=0;
        for(const auto& r:zero_stride.records)if(r.kind==1 && u32(r.p,8)==5 && u32(r.p,40)==0)vertex_reflection=u64(r.p,64);
        for(auto& r:zero_stride.records)if(r.kind==1) {
            if(u32(r.p,8)==10)put(r.p,u32(r.p,40)+32,0,4);
            if(u64(r.p,0)==vertex_reflection){put(r.p,56+36,0,4);put(r.p,32,hash(std::span(r.p).subspan(56)));}
        }
        decode(zero_stride.wire());
    }
    {
        auto raw=f;
        for(auto& r:raw.records)if(r.kind==1 && u32(r.p,8)==9) {
            const auto data=u64(r.p,u32(r.p,32)+16);section(r.p,48,1,32);auto at=u32(r.p,48);
            put(r.p,at,0x825084F8,4);put(r.p,at+12,4,4);put(r.p,at+16,UINT64_C(15)<<60);put(r.p,at+24,data);put(r.p,16,r.p.size());
        }
        check(report(decode(raw.wire())).find("raw_constant PC=")!=std::string::npos,"inspect raw producer association");
        auto relocated=raw;for(auto& r:relocated.records)if(r.kind==1 && u32(r.p,8)==9)put(r.p,u32(r.p,48)+4,0x91000000,4);
        check(compare(decode(raw.wire()),decode(relocated.wire())).empty(),"raw constant source is provenance only");
        for(auto& r:raw.records)if(r.kind==1 && u32(r.p,8)==9)put(r.p,u32(r.p,48)+16,1);
        rejects(raw.wire(),"invalid raw constant write bytes");
        auto incomplete=f;
        for(auto& r:incomplete.records)if(r.kind==1 && u64(r.p,0)==incomplete.cpu) {
            put(r.p,88,5,4);section(r.p,104,1,16);auto at=u32(r.p,104);put(r.p,at+8,16);put(r.p,16,r.p.size());
        }
        check(!decode(incomplete.wire()).replayable(),"partial initialized bytes cannot become successful content");
        for(auto& r:incomplete.records)if(r.kind==1 && u64(r.p,0)==incomplete.cpu)put(r.p,u32(r.p,104)+8,65);
        rejects(incomplete.wire(),"outside owned bytes");
    }
    auto header_id=[](const Fixture& fixture,uint32_t kind) {
        for(const auto& r:fixture.records)if(r.kind==1 && u32(r.p,8)==kind)return u64(r.p,kind==14?176:96);
        throw std::runtime_error("missing header fixture");
    };
    for(auto kind:{14u,16u}) {
        const auto at=kind==14?168u:88u;
        auto mutate=[&](size_t member,uint64_t value,unsigned width,const char* reason) {
            change([&](auto& fixture){for(auto& r:fixture.records)if(r.kind==1 && u32(r.p,8)==kind){put(r.p,member,value,width);break;}},reason);
        };
        mutate(at+4,2,4,"header association presence");
        mutate(at,0,4,"header association presence");
        mutate(at+4,0,4,"header association presence");
        mutate(at+8,0,8,"missing/forward");
        mutate(at+8,f.allocation,8,"wrong reference kind");
        mutate(24,kind==14?168:88,4,"block length/prefix mismatch");
        auto absent=f;
        for(auto& r:absent.records)if(r.kind==1 && u32(r.p,8)==kind){put(r.p,at,0,4);put(r.p,at+4,0,4);}
        rejects(absent.wire(),"absent header association has bytes");
        for(auto& r:absent.records)if(r.kind==1 && u32(r.p,8)==kind)put(r.p,at+8,0);
        decode(absent.wire());
        for(auto size_delta:{-1,1}) {
            auto wrong=f;const auto blob=header_id(wrong,kind);
            for(auto& r:wrong.records)if(r.kind==1 && u64(r.p,0)==blob) {
                r.p.resize(r.p.size()+size_delta);put(r.p,16,r.p.size());put(r.p,44,r.p.size()-56,4);put(r.p,52,r.p.size()-56,4);
                put(r.p,32,hash(std::span(r.p).subspan(56)));break;
            }
            rejects(wrong.wire(),"header association ByteBlob size");
        }
        auto relocated=f;
        for(auto& r:relocated.records)if(r.kind==1 && u32(r.p,8)==kind)put(r.p,at,0x91000200,4);
        check(compare(t,decode(relocated.wire())).empty(),"header address is provenance only");
        auto premature=f;
        for(auto& r:premature.records)if(r.kind==2 && u32(r.p,16)==5) {
            put(r.p,16,7,4);put(r.p,32,header_id(premature,kind));put(r.p,40,1,4);put(r.p,48,1);break;
        }
        rejects(premature.wire(),"new reference after Release");
    }
    // Raw f1 bits remain distinct even when their effective binary32 value matches.
    auto clear_depth=complete;
    for(auto& r:clear_depth.records)if(r.kind==1 && u32(r.p,8)==17){put(r.p,64,0x3f000000,4);put(r.p,128,0x3fe0000000000001ull);}
    auto clear_depth_trace=decode(clear_depth.wire());
    check(clear_depth_trace.replayable(),"raw binary64 Clear operand inspectable");
    check(encode(clear_depth_trace)==clear_depth.wire(),"raw binary64 Clear operand lossless");
    auto rounded_depth=clear_depth;
    for(auto& r:rounded_depth.records)if(r.kind==1 && u32(r.p,8)==17)put(r.p,128,0x3fe0000000000000ull);
    check(!compare(clear_depth_trace,decode(rounded_depth.wire())).empty(),"Clear f1 bits are independent of binary32 effective depth");
    auto old_clear=complete;
    for(auto& r:old_clear.records)if(r.kind==1 && u32(r.p,8)==17){r.p.resize(128);put(r.p,16,128);put(r.p,24,128,4);}
    rejects(old_clear.wire(),"block length/prefix mismatch");
    // The owned raw-header associations do not make unresolved typed views encodable.
    auto unverified_views=complete;
    for(auto& r:unverified_views.records)if(r.kind==1 && u32(r.p,8)==18)put(r.p,136,0,4);
    check(!decode(unverified_views.wire()).replayable(),"valid typed views allow unverified Resolve inspection");
    for(auto [kind,at,reason]:{std::tuple{16u,68u,"invalid depth/sample count"},
                             {14u,88u,"zero texture dimensions"},
                             {14u,136u,"empty texture mip/layer range"}}) {
        auto unknown=unverified_views;
        for(auto& r:unknown.records)if(r.kind==1 && u32(r.p,8)==kind){put(r.p,at,0,4);break;}
        rejects(unknown.wire(),reason);
    }
    // Wire hashes remain mandatory after Resume 5; zero is native-only.
    auto up=complete;put(up.records[up.draw].p,20,2,4);put(up.records[up.draw].p,84,4,4);
    for(auto& r:up.records)if(r.kind==1 && u32(r.p,8)==10){put(r.p,56,0x90000000,4);put(r.p,60,16,4);put(r.p,64,u64(up.records[1].p,0));}
    check(decode(up.wire()).replayable(),"complete owned UP fixture");
    auto no_up_hash=up;put(no_up_hash.records[1].p,32,0);rejects(no_up_hash.wire(),"ByteBlob content hash mismatch");
    auto overwritten_up=up;
    std::fill(overwritten_up.records[1].p.begin()+56,overwritten_up.records[1].p.end(),0x5a);
    put(overwritten_up.records[1].p,32,hash(std::span(overwritten_up.records[1].p).subspan(56)));
    check(decode(overwritten_up.wire()).replayable(),"independent overwritten UP fixture");
    check(!compare(decode(up.wire()),decode(overwritten_up.wire())).empty(),"UP ownership cannot reuse the prior blob identity/content");
    // M7 v3 preserves physical fetch slots, including VS slots 16..31.
    auto texture_slots=[&](const std::vector<uint32_t>& slots) {
        auto fixture=complete;uint64_t view=0,sampler=0;
        std::map<uint64_t,uint32_t> reflections;
        for(auto& r:fixture.records)if(r.kind==1) {
            auto k=u32(r.p,8);
            if(k==14)view=u64(r.p,0);
            if(k==15)sampler=u64(r.p,0);
            if(k==5)reflections[u64(r.p,64)]=u32(r.p,40);
        }
        for(auto& r:fixture.records)if(r.kind==1) {
            auto& p=r.p;
            if(auto it=reflections.find(u64(p,0));it!=reflections.end()) {
                // Insert physical texture/sampler arrays after the fetch array.
                size_t at=56+(it->second==0?64:20);
                for(unsigned kind=0;kind<2;++kind) {
                    put(p,at,slots.size(),4);p.insert(p.begin()+at+4,slots.size()*4,0);
                    for(size_t i=0;i<slots.size();++i)put(p,at+4+i*4,slots[i],4);
                    at+=4+slots.size()*4;
                }
                put(p,44,p.size()-56,4);put(p,52,p.size()-56,4);put(p,16,p.size());
                put(p,32,hash(std::span(p).subspan(56)));
            }
            if(u32(p,8)==8) {
                section(p,32,uint32_t(2*slots.size()),64);put(p,16,p.size());
                for(uint32_t stage=0;stage<2;++stage)for(size_t i=0;i<slots.size();++i) {
                    size_t at=48+(stage*slots.size()+i)*64;put(p,at,stage,4);put(p,at+4,slots[i],4);
                    put(p,at+8,fixture.resolved);put(p,at+16,view);put(p,at+24,sampler);
                }
            }
        }
        // Resolve before sampling the produced version; keep producer/cutoff order exact.
        std::swap(fixture.records[fixture.draw],fixture.records[fixture.draw+1]);
        for(size_t i=0;i<2;++i){auto& r=fixture.records[fixture.draw+i];r.sequence=3+i;put(r.p,8,r.sequence);}
        for(auto& r:fixture.records) {
            if(r.kind==1 && u64(r.p,0)==fixture.resolved)put(r.p,80,3);
            if(r.kind==4 && u32(r.p,64)==1)put(r.p,16,3);
            if(r.kind==2 && u32(r.p,16)==7)put(r.p,48,4);
        }
        return fixture;
    };
    for(uint32_t slot:{0u,15u,16u,31u}) {
        auto fixture=texture_slots({slot});auto bytes=fixture.wire();
        check(decode(bytes).replayable(),"physical texture slot must join reflection and binding");
        check(encode(decode(bytes))==bytes,"physical slot byte-exact roundtrip");
    }
    std::vector<uint32_t> all_slots(32);std::iota(all_slots.begin(),all_slots.end(),0);
    auto all_textures=texture_slots(all_slots);auto all_texture_wire=all_textures.wire();
    check(decode(all_texture_wire).replayable(),"all 32 physical texture and sampler slots in both stages");
    check(encode(decode(all_texture_wire))==all_texture_wire,"32-slot byte-exact roundtrip");
    rejects(texture_slots({32}).wire(),"out-of-range scalar");
    auto invalid_binding=texture_slots({31});
    for(auto& r:invalid_binding.records)if(r.kind==1 && u32(r.p,8)==8){put(r.p,52,32,4);break;}
    rejects(invalid_binding.wire(),"out-of-range scalar");
    auto invalid_sampler=texture_slots({31});uint64_t vertex_reflection=0;
    for(const auto& r:invalid_sampler.records)if(r.kind==1 && u32(r.p,8)==5 && !u32(r.p,40))vertex_reflection=u64(r.p,64);
    for(auto& r:invalid_sampler.records)if(r.kind==1 && u64(r.p,0)==vertex_reflection) {
        put(r.p,132,32,4);put(r.p,32,hash(std::span(r.p).subspan(56)));break;
    }
    rejects(invalid_sampler.wire(),"out-of-range scalar");
    auto duplicate_slot=texture_slots({16,16});rejects(duplicate_slot.wire(),"duplicate reflection slot");
    all_slots.push_back(0);rejects(texture_slots(all_slots).wire(),"reflection slot count");
    const uint32_t wrong_versions[]={0u,2u,3u,sfr::shaders::translator_version-1,sfr::shaders::translator_version+1,UINT32_MAX};
    for(uint32_t version:wrong_versions)
        change([&](auto& b){for(auto& r:b.records)if(r.kind==1 && u32(r.p,8)==5){put(r.p,48,version,4);break;}},"shader policy/version mismatch");
    for(uint32_t options:{8u,9u,13u,UINT32_MAX})
        change([&](auto& b){for(auto& r:b.records)if(r.kind==1 && u32(r.p,8)==5){put(r.p,44,options,4);break;}},"shader policy/version mismatch");
    for(bool vector:{false,true})for(bool descriptor:{false,true}) {
        Fixture operands;operands.make(vector,descriptor);auto bytes=operands.wire();auto decoded=decode(bytes);
        check(encode(decoded)==bytes,"Resolve association roundtrip");
        auto text=report(decoded);
        check(text.find("vector present="+std::to_string(vector))!=std::string::npos && text.find("descriptor present="+std::to_string(descriptor))!=std::string::npos,"inspect both Resolve associations");
    }
    for(auto [vector_size,descriptor_size]:{std::pair{15u,64u},{17u,64u},{16u,63u},{16u,65u}}) {
        Fixture wrong;wrong.make(true,true,vector_size,descriptor_size);rejects(wrong.wire(),"Resolve operand ByteBlob size mismatch");
    }
    auto operand_change=[&](size_t at,uint64_t value,unsigned width,const std::string& error) {
        change([&](auto& b){for(auto& r:b.records)if(r.kind==1 && u32(r.p,8)==18){put(r.p,at,value,width);break;}},error);
    };
    for(auto at:{160u,176u}) {
        operand_change(at+4,2,4,"presence mismatch");
        operand_change(at+4,0,4,"presence mismatch");
        operand_change(at,0x90000001,4,"provenance mismatch");
        operand_change(at+8,0,8,"missing/forward");
        operand_change(at+8,999999,8,"missing/forward");
        operand_change(at+8,f.cpu,8,"wrong reference kind");
        auto absent=f;
        for(auto& r:absent.records)if(r.kind==1 && u32(r.p,8)==18) {
            put(r.p,at,0,4);put(r.p,at+4,0,4);put(r.p,at==160?216:232,0);
        }
        rejects(absent.wire(),"absent Resolve operand has nonzero blob ID");
        for(auto& r:absent.records)if(r.kind==1 && u32(r.p,8)==18){put(r.p,at+8,0);put(r.p,at,16,4);}
        rejects(absent.wire(),"provenance mismatch");
        auto unverified=f;
        for(auto& r:unverified.records)if(r.kind==1 && u32(r.p,8)==18){put(r.p,136,0,4);put(r.p,at+8,0);}
        rejects(unverified.wire(),"missing/forward");
    }
    operand_change(208,9,4,"missing Resolve operand raw arguments");
    operand_change(224,0x10068,4,"missing Resolve operand raw arguments");
    auto moved=f;
    for(auto& r:moved.records)if(r.kind==1 && u32(r.p,8)==18) {
        put(r.p,160,0x91000000,4);put(r.p,216,0x91000007);put(r.p,176,0x91000100,4);put(r.p,232,0x91000100);
    }
    check(compare(t,decode(moved.wire())).empty(),"Resolve provenance addresses are not semantics");
    auto equal_blobs=f;
    for(auto& r:equal_blobs.records)if(r.kind==1 && u64(r.p,0)==equal_blobs.vector) {
        std::fill(r.p.begin()+56,r.p.end(),1);put(r.p,32,hash(std::span(r.p).subspan(56)));
    }
    auto alias=equal_blobs;uint64_t same_bytes=0;
    for(const auto& r:alias.records)if(r.kind==1 && u32(r.p,8)==9)same_bytes=u64(r.p,80);
    for(auto& r:alias.records)if(r.kind==1 && u32(r.p,8)==18)put(r.p,168,same_bytes);
    check(compare(decode(equal_blobs.wire()),decode(alias.wire())).empty(),"equal Resolve blob contents with different definition identities");
    operand_change(24,160,4,"block length/prefix mismatch");
    for(size_t n:{size_t(0),size_t(7),size_t(255),size_t(270),wire.size()-1,wire.size()-96})rejects(Bytes(wire.begin(),wire.begin()+n),"");
    auto bad=wire;bad[248]^=1;rejects(bad,"header checksum");bad=wire;bad[300]^=1;rejects(bad,"record checksum");
    bad=wire;put(bad,20,1,4);reheader(bad);rejects(bad,"schema 1 is incompatible");
    for(auto [at,v]:{std::pair{8u,2u},{16u,2u},{20u,1u},{20u,2u},{20u,3u},{24u,0u},{24u,3u},{28u,8u},{132u,2u}}){bad=wire;put(bad,at,v,4);reheader(bad);rejects(bad,at<=20?"schema":"policy");}
    for(uint32_t version:wrong_versions){bad=wire;put(bad,128,version,4);reheader(bad);rejects(bad,"policy");}
    bad=wire;put(bad,256,99,4);rejects(bad,"unknown enum");bad=wire;put(bad,260,1,4);rejects(bad,"record flags");
    bad=wire;put(bad,264,UINT64_MAX);rejects(bad,"payload exceeds");bad=wire;bad.push_back(0);rejects(bad,"trailing bytes");
    rejects(wire,"memory budget",wire.size()*2);
    change([](auto& b){put(b.records[0].p,12,1,4);},"schema 1 is incompatible");
    change([](auto& b){put(b.records[0].p,12,2,4);},"schema 2 is incompatible");
    change([](auto& b){put(b.records[0].p,12,3,4);},"schema 3 is incompatible");
    change([](auto& b){put(b.records[0].p,8,22,4);},"unknown enum");
    change([](auto& b){put(b.records[1].p,0,1);},"duplicate");
    change([](auto& b){put(b.records[2].p,32,9999);},"missing/forward");
    change([](auto& b){put(b.records[2].p,32,2);},"wrong reference kind");
    change([](auto& b){put(b.records[0].p,56,UINT64_MAX);},"nonzero reserved");
    change([](auto& b){put(b.records[1].p,44,UINT32_MAX,4);put(b.records[1].p,48,UINT32_MAX,4);},"section");
    change([](auto& b){for(auto& r:b.records)if(r.kind==1 && u32(r.p,8)==14){put(r.p,48,UINT64_MAX);put(r.p,256,1);break;}},"mip offset overflow");
    change([](auto& b){for(auto& r:b.records)if(r.kind==1 && u64(r.p,0)==b.gpu){put(r.p,80,2);break;}},"wrong/repeated producer");
    change([](auto& b){for(auto& r:b.records)if(r.kind==1 && u32(r.p,8)==10){put(r.p,80,b.resolved);break;}},"use before version producer");
    change([](auto& b){for(auto& r:b.records)if(r.kind==2 && u32(r.p,16)==7){put(r.p,32,b.gpu);put(r.p,40,4,4);put(r.p,48,5);break;}},"new reference after Release");
    change([](auto& b){for(auto i=b.records.begin();i!=b.records.end();++i)if(i->kind==5){b.records.erase(i);break;}},"unfinished completion ticket");
    change([](auto& b){for(auto& r:b.records)if(r.kind==5){put(r.p,24,0,4);break;}},"unknown enum");
    change([](auto& b){for(auto& r:b.records)if(r.kind==4){put(r.p,24,99);break;}},"published cutoff");
    change([](auto& b){for(auto& r:b.records)if(r.kind==2 && u32(r.p,16)==5){put(r.p,48,b.cpu);break;}},"wrong reference kind");
    change([](auto& b){for(auto& r:b.records)if(r.kind==1 && u32(r.p,8)==5){put(r.p,32,u64(r.p,32)^1);break;}},"shader key/container");
    change([](auto& b){for(auto& r:b.records)if(r.kind==1 && u32(r.p,8)==9){put(r.p,96,15);break;}},"constant byte length");
    change([](auto& b){for(auto& r:b.records)if(r.kind==2 && u32(r.p,16)==4){put(r.p,64,1);break;}},"nonzero reserved");
    auto divergence=[&](const std::function<void(Fixture&)>& mutate,uint64_t sequence=3){auto other=f;mutate(other);auto diff=compare(t,decode(other.wire()));check(diff.find("first semantic divergence")!=std::string::npos && diff.find("sequence="+std::to_string(sequence))!=std::string::npos && diff.find("PC=0x")!=std::string::npos && diff.find("LR=0x")!=std::string::npos,"semantic divergence provenance: "+diff);};
    for(bool vector:{false,true})divergence([&](auto& b){for(auto& r:b.records)if(r.kind==1 && u64(r.p,0)==(vector?b.vector:b.descriptor)){r.p.back()^=1;put(r.p,32,hash(std::span(r.p).subspan(56)));break;}},4);
    for(auto kind:{14u,16u})divergence([&](auto& b){const auto header=header_id(b,kind);for(auto& r:b.records)if(r.kind==1 && u64(r.p,0)==header){r.p.back()^=1;put(r.p,32,hash(std::span(r.p).subspan(56)));break;}},kind==14?4:1);
    divergence([](auto& b){put(b.records[b.draw].p,84,4,4);});
    divergence([](auto& b){for(auto& r:b.records)if(r.kind==1 && u32(r.p,8)==9){put(r.p,72,1,4);break;}});
    divergence([](auto& b){put(b.records[b.draw].p,80,2,4);});
    divergence([](auto& b){for(auto& r:b.records)if(r.kind==1 && u32(r.p,8)==12 && u64(r.p,56)==b.gpu && u64(r.p,64)==b.gpu){put(r.p,56,b.cpu);put(r.p,64,b.cpu);break;}});
    divergence([](auto& b){auto i=b.draw;std::swap(b.records[i],b.records[i-1]);for(size_t at=i-1;at<=i;++at){b.records[at].sequence=at==i?3:2;put(b.records[at].p,8,b.records[at].sequence);}},2);
    Fixture multi=f,second(10000);second.make();
    put(second.records[0].p,32,2); // New allocation lifetime at the same guest header labels.
    // Same guest labels, new header lifetimes and bytes in the next frame.
    Bytes guest_surface(40,0x62),guest_texture(52,0x72);
    for(auto kind:{14u,16u}) {
        const auto header=header_id(second,kind);const auto& guest=kind==14?guest_texture:guest_surface;
        for(auto& r:second.records)if(r.kind==1 && u64(r.p,0)==header) {
            std::copy(guest.begin(),guest.end(),r.p.begin()+56);put(r.p,32,hash(std::span(r.p).subspan(56)));break;
        }
    }
    guest_surface.clear();guest_texture.clear();
    for(auto r:second.records) {
        if(r.frame)r.frame=2;
        if(r.kind==1 && u32(r.p,8)==4 && u64(r.p,80))put(r.p,80,u64(r.p,80)+7);
        if(r.kind==2){r.sequence+=7;put(r.p,0,2);put(r.p,8,r.sequence);if(u32(r.p,16)==7)put(r.p,48,u64(r.p,48)+7);}
        if(r.kind==2 && (r.sequence==9 || r.sequence==13)) {
            put(r.p,16,7,4);put(r.p,32,header_id(f,r.sequence==9?16:14));put(r.p,40,1,4);put(r.p,48,4);
        }
        if(r.kind==4){put(r.p,16,u64(r.p,16)+7);put(r.p,24,u64(r.p,24)+7);}
        if(r.kind==5)r.sequence+=7;
        multi.records.push_back(std::move(r));
    }
    const auto retained_headers=decode(multi.wire());
    check(retained_headers.frames().size()==2,"contiguous frames and retained definitions");
    for(auto kind:{14u,16u})for(const auto* fixture:{&f,&second}) {
        const auto& definition=retained_headers.definitions().at(header_id(*fixture,kind));
        const auto& payload=retained_headers.records()[definition.record].payload;
        check(payload.back()==(fixture==&f?(kind==14?0x54:0x53):(kind==14?0x72:0x62)),"retained header bytes survive guest overwrite/free/reuse");
    }
    for(const auto& r:t.records())if(r.kind==3 || r.kind==6) {
        bad=wire;put(bad,size_t(r.offset)+48,u64(r.payload,0)+1);
        Bytes checksum(bad.begin()+size_t(r.offset),bad.begin()+size_t(r.offset)+40);checksum.insert(checksum.end(),bad.begin()+size_t(r.offset)+48,bad.begin()+size_t(r.offset)+48+r.payload.size());put(bad,size_t(r.offset)+40,hash(checksum));
        rejects(bad,r.kind==3?"FrameEnd":"footer count");
        bad=wire;bad[size_t(r.offset)+48+(r.kind==3?96:32)]^=1;
        checksum.assign(bad.begin()+size_t(r.offset),bad.begin()+size_t(r.offset)+40);checksum.insert(checksum.end(),bad.begin()+size_t(r.offset)+48,bad.begin()+size_t(r.offset)+48+r.payload.size());put(bad,size_t(r.offset)+40,hash(checksum));
        rejects(bad,r.kind==3?"FrameEnd checksum":"footer checksum");
    }
    auto failed=complete;
    for(auto& r:failed.records)if(r.kind==5){put(r.p,8,0);put(r.p,24,3,4);put(r.p,28,7,4);break;}
    check(!decode(failed.wire()).replayable(),"failed completions must block replay");
    auto unresolved=complete;for(auto& r:unresolved.records)if(r.kind==1 && u32(r.p,8)==18){put(r.p,136,0,4);break;}
    check(!decode(unresolved.wire()).replayable(),"unverified resolves must block replay");
    auto shader_options=f;for(auto& r:shader_options.records)if(r.kind==1 && u32(r.p,8)==5){put(r.p,44,5,4);break;}
    check(compare(t,decode(shader_options.wire())).find("incompatible:")==0,"shader options policy mismatch");
    for(auto at:{32u,64u,96u,136u,144u,192u,224u}){bad=wire;bad[at]^=2;reheader(bad);check(compare(t,decode(bad)).find("incompatible:")==0,"policy incompatibility");}
    if(argc==2) {
        std::filesystem::create_directories(argv[1]);
        auto write=[&](const char* name,const Bytes& bytes) {
            std::ofstream out(std::filesystem::path(argv[1])/name,std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());check(bool(out),"fixture write");
        };
        write("synthetic.s2trace",wire);write("stencil.s2trace",stencil.wire());write("physical-slots.s2trace",all_texture_wire);
        write("headers-retained.s2trace",multi.wire());write("owned-up.s2trace",up.wire());
        write("clear-depth.s2trace",clear_depth.wire());
        write("unverified-views.s2trace",unverified_views.wire());
        auto unknown_surface=unverified_views;
        for(auto& r:unknown_surface.records)if(r.kind==1 && u32(r.p,8)==16){put(r.p,68,0,4);break;}
        write("unknown-surface.s2trace",unknown_surface.wire());
    }
    std::cout<<"S2TRACE: all block/packet/completion kinds, roundtrip, renumbering, policy, corruption and provenance checks passed\n";return 0;
} catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
