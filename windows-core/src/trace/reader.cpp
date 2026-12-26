// SPDX-License-Identifier: GPL-3.0-or-later
#include "reader.h"
#include "gfx/contract/trace.h"
#include "shaders/shader_library.h"
#include <algorithm>
#include <bit>
#include <fstream>
#include <limits>
#include <numeric>
#include <set>
#include <sstream>
#include <tuple>
#include <xxhash.h>

namespace core::trace {
namespace {
void need(bool b, const char* s) { if (!b) throw std::runtime_error(s); }
void range(uint64_t off, uint64_t n, uint64_t size) { need(off <= size && n <= size-off, "range/overflow outside owned bytes"); }
constexpr uint32_t fixed[] = {0,56,80,56,120,80,56,144,48,64,72,64,48,48,248,104,128,136,192,136,88,72};
void zeros(std::span<const uint8_t> p, size_t at, size_t n) { range(at,n,p.size()); need(std::all_of(p.begin()+at,p.begin()+at+n,[](auto v){return v==0;}), "nonzero reserved/unused field"); }
void en(uint32_t v, uint32_t lo, uint32_t hi) { need(v>=lo && v<=hi,"unknown enum or out-of-range scalar"); }
void rates(std::span<const uint8_t> p, size_t at) {
    for (size_t i : {at,at+8}) need(u32(p,i) && u32(p,i+4) && std::gcd(u32(p,i),u32(p,i+4))==1,"invalid unreduced rate");
}
void extent(std::span<const uint8_t> p, size_t at, bool window=false) {
    need((u32(p,at) && u32(p,at+4)) || (window && !u32(p,at) && !u32(p,at+4)),"invalid extent");
    need(u32(p,at+8) && u32(p,at+12),"invalid depth/sample count");
}
uint64_t digest(std::span<const uint8_t> a, std::span<const uint8_t> b) {
    XXH64_state_t* s=XXH64_createState(); need(s!=nullptr,"hash allocation failed");
    XXH64_reset(s,0); XXH64_update(s,a.data(),a.size()); XXH64_update(s,b.data(),b.size());
    auto h=XXH64_digest(s); XXH64_freeState(s); return h;
}
struct Hasher {
    XXH64_state_t* s=XXH64_createState();
    Hasher() { need(s!=nullptr,"hash allocation failed"); XXH64_reset(s,0); }
    ~Hasher(){XXH64_freeState(s);}
    void add(std::span<const uint8_t> b){XXH64_update(s,b.data(),b.size());}
    uint64_t value() const{return XXH64_digest(s);}
    void reset(){XXH64_reset(s,0);}
};
}
uint32_t u32(std::span<const uint8_t> p, size_t at) {
    range(at,4,p.size()); return uint32_t(p[at]) | uint32_t(p[at+1])<<8 | uint32_t(p[at+2])<<16 | uint32_t(p[at+3])<<24;
}
uint64_t u64(std::span<const uint8_t> p, size_t at) { return u32(p,at) | uint64_t(u32(p,at+4))<<32; }
void put(Bytes& p, size_t at, uint64_t v, unsigned width) {
    need(width==4 || width==8,"invalid scalar width"); range(at,width,p.size());
    for(unsigned i=0;i<width;++i)p[at+i]=uint8_t(v>>(8*i));
}
uint64_t hash(std::span<const uint8_t> p) { return XXH64(p.data(),p.size(),0); }
Error::Error(std::string reason, uint64_t o, uint64_t f, uint64_t s)
    :std::runtime_error(std::move(reason)+" offset="+std::to_string(o)+" frame="+std::to_string(f)+" sequence="+std::to_string(s)),offset(o),frame(f),sequence(s){}

class Validator {
    Trace t;
    Record* r=nullptr;
    uint64_t budget, charged=0, seq=0, frame=1, last_id=0, last_ticket=0;
    uint64_t packets=0, definitions=0, snapshot=0;
    std::map<uint64_t,uint64_t> released, last_use, produced, latest_version;
    std::map<uint64_t,size_t> tickets;
    std::set<uint64_t> results, requested;
    struct ShaderUse {std::vector<uint32_t> instructions,slots,strides;std::set<uint32_t> textures;};
    std::map<uint64_t,ShaderUse> shader_uses;
    std::map<std::tuple<uint64_t,uint32_t,uint32_t>,uint64_t> programs;
    std::vector<uint64_t> deps;
    Frame f{};
    bool ended=false;
    void charge(uint64_t n) { need(n<=budget-charged,"trace memory budget exceeded"); charged+=n; }
    const Bytes& block(uint64_t id, uint32_t kind, bool optional=false) {
        if(!id && optional) { static const Bytes empty; return empty; }
        auto it=t.definitions_.find(id);
        if(!id || it==t.definitions_.end())throw std::runtime_error("missing/forward definition ID="+std::to_string(id)+" kind="+std::to_string(kind));
        need(!kind || it->second.kind==kind,"wrong reference kind");
        need(!released.contains(id),"new reference after Release");
        return t.records_[it->second.record].payload;
    }
    uint64_t ref(size_t at, uint32_t kind, bool optional=false) {
        auto id=u64(r->payload,at); block(id,kind,optional); r->refs.push_back(at);
        if(id) deps.push_back(id); return id;
    }
    uint64_t blob_size(uint64_t id) {const auto& p=block(id,1); return u32(p,44);}
    std::span<const uint8_t> blob(uint64_t id) {
        const auto& p=block(id,1); return std::span(p).subspan(u32(p,40),u32(p,52));
    }
    uint64_t allocation(uint64_t version) {return u64(block(u64(block(version,4),32),3),32);}
    uint64_t subresource(uint64_t view,uint32_t mip,uint32_t layer) {
        const auto& p=block(view,14);
        for(size_t at=u32(p,152),end=at+u32(p,164);at<end;at+=48)if(u32(p,at)==mip && u32(p,at+4)==layer)return (u32(p,at+44)&1) && u64(p,40)?u64(p,40):u64(p,32);
        throw std::runtime_error("missing texture subresource layout");
    }
    void version_range(uint64_t id, uint64_t off, uint64_t n) {range(off,n,u64(block(id,4),72));}
    void byte_range(uint64_t id, uint64_t off, uint64_t n) {range(off,n,blob_size(id));}
    std::vector<size_t> section(size_t at, uint32_t stride, size_t& end) {
        const auto& p=r->payload; auto off=u32(p,at), count=u32(p,at+4), step=u32(p,at+8), n=u32(p,at+12);
        if(!count) {zeros(p,at,16);return {};}
        need(step==stride && uint64_t(count)*stride==n && off==end,"invalid section stride/count/contiguity");
        range(off,n,p.size());
        if(stride==1){end+=n;return {};}
        charge(uint64_t(count)*sizeof(size_t));
        std::vector<size_t> out; out.reserve(count);
        for(uint32_t i=0;i<count;++i)out.push_back(size_t(off)+size_t(i)*stride);
        end+=n;return out;
    }
    void warn(std::string s) { if(std::find(t.unverified_.begin(),t.unverified_.end(),s)==t.unverified_.end())t.unverified_.push_back(std::move(s)); }
    void constant(uint32_t stage,uint32_t kind,uint32_t first,uint32_t count,uint64_t n) {
        en(stage,0,1);en(kind,1,3);need(count>0,"empty constant range");
        uint32_t limit=kind==1?256:kind==2?16:32;
        range(first,count,limit);
        need(n==(kind==1?uint64_t(count)*16:kind==2?uint64_t(count)*4:count/8),"constant byte length mismatch");
        if(kind==3)need(first%32==0 && count%32==0,"unaligned boolean constant range");
    }
    void shader(uint64_t id) {
        const auto& p=block(id,5); auto container=blob(u64(p,56));
        auto key=sfr::shaders::make_key(container,{u32(p,44)});
        need(key.hash==u64(p,32) && uint32_t(key.type)==u32(p,40),"shader key/container mismatch");
        auto identity=std::tuple(key.hash,uint32_t(key.type),key.options.bits);auto old=programs.find(identity);
        if(old!=programs.end()){auto prior=blob(u64(block(old->second,5),56));need(std::equal(container.begin(),container.end(),prior.begin(),prior.end()),"shader key collision with conflicting container");}
        else {charge(128);programs.emplace(identity,id);}
        if(!u64(p,64))return;
        auto b=blob(u64(p,64));size_t at=0;
        auto word=[&](){auto v=u32(b,at);at+=4;return v;};
        auto count=[&](size_t stride){auto n=word();range(at,uint64_t(n)*stride,b.size());return n;};
        need(word()==1,"unknown reflection schema");
        uint32_t range_kind=0;
        for(auto limit:{256u,32u,32u}) {uint32_t end=0,n=count(8);for(uint32_t i=0;i<n;++i){auto first=word(), c=word();need(c && first>=end,"invalid reflection range order");range(first,c,limit);if(range_kind==2){const auto base=u32(p,40)*16;need(first>=base && first+c<=base+16,"reflection integer stage/slot mismatch");}end=first+c;}++range_kind;}
        ShaderUse reflection;
        auto fetches=count(44);need(fetches<=256,"reflection fetch count");
        for(uint32_t i=0;i<fetches;++i) {
            reflection.instructions.push_back(word());auto slot=word();en(slot,0,95);reflection.slots.push_back(slot);
            en(word(),0,31);en(word(),0,3);auto stride=word();need(stride<=UINT32_MAX/4,"reflection fetch stride overflow");reflection.strides.push_back(stride*4);en(word(),0,63);
            en(word(),0,1);en(word(),0,1);word();word();en(word(),0,1);
        }
        for(int k=0;k<2;++k){auto n=count(4);need(n<=32,"reflection slot count");std::set<uint32_t> seen;for(uint32_t i=0;i<n;++i){auto slot=word();en(slot,0,31);need(seen.insert(slot).second,"duplicate reflection slot");}if(!k)reflection.textures=std::move(seen);}
        auto n=count(16);need(n<=31,"reflection interpolator count");
        for(uint32_t i=0;i<n;++i){en(word(),0,30);en(word(),0,13);en(word(),0,15);en(word(),0,15);}
        need(word()==uint64_t(fetches)*48 && at==b.size(),"reflection descriptor size/trailing bytes");
        charge(256+fetches*32+reflection.textures.size()*64);shader_uses.emplace(id,std::move(reflection));
    }
    void definition();
    void packet();
    void ticket();
    void result();
    void use(uint64_t id, bool output=false) {
        if(!id)return;std::vector<uint64_t> work{id};std::set<uint64_t> seen;
        while(!work.empty()) {
            auto current=work.back();work.pop_back();if(!seen.insert(current).second)continue;
            const auto& d=t.definitions_.at(current);const auto& p=block(current,d.kind);last_use[current]=seq;
            if(d.kind==2 && u32(p,64)==5)warn("used allocation storage/lifetime unclassified: allocation="+std::to_string(current));
            if(d.kind==14 && u32(p,184))warn("used texture view unclassified: view="+std::to_string(current));
            if(d.kind==16 && u32(p,104))warn("used surface view unclassified: view="+std::to_string(current));
            if(d.kind==4) {
                if(u32(p,88)==5)warn("used resource content unclassified: version="+std::to_string(current));
                auto producer=u64(p,80);
                if(producer) {
                    if(current==id && output) {need(producer==seq && !produced.contains(current),"version output has wrong/repeated producer sequence");produced[current]=seq;}
                    else need(produced.contains(current) && produced.at(current)<=seq,"use before version producer");
                }
            }
            work.insert(work.end(),d.dependencies.begin(),d.dependencies.end());
        }
    }
    // Target/recipe outputs are validated separately; traversing them as inputs would
    // reject the sole permitted forward sequence reference (the current producer).
    void target(uint64_t id) {
        const auto& p=block(id,12);last_use[id]=seq;
        for(size_t at=u32(p,32), end=at+u32(p,44);at<end;at+=32) {
            auto before=u64(p,at+8), after=u64(p,at+16);
            if(after!=before)need(u64(block(after,4),48)==before && u32(block(after,4),88)==3,"target output version/predecessor mismatch");
            use(before);use(after,after!=before);use(u64(p,at+24));
        }
    }
public:
    explicit Validator(uint64_t b):budget(b){}
    Trace run(std::span<const uint8_t> input);
};

void Validator::definition() {
    auto& p=r->payload;need(p.size()>=32,"short BlockHeader");
    auto id=u64(p,0);auto kind=u32(p,8);en(kind,1,21);
    need(id>last_id && !t.definitions_.contains(id),"duplicate/nonmonotonic definition ID");
    need(u32(p,12)==gfx::contract::block_schema,"unsupported block schema; expected 5 (schema 1 is incompatible; schema 2 is incompatible; schema 3 is incompatible; schema 4 is incompatible)");
    need(u64(p,16)==p.size() && u32(p,24)==fixed[kind],"block length/prefix mismatch");
    zeros(p,28,4);range(0,fixed[kind],p.size());size_t end=fixed[kind];deps.clear();
    auto section_at=[&](size_t off,uint32_t stride){return section(off,stride,end);};
    auto provenance=[&](size_t off){ref(off,13,true);};
    auto owned_header=[&](size_t at,uint32_t size) {
        auto address=u32(p,at),present=u32(p,at+4);
        need(present<=1 && bool(address)==bool(present),"header association presence/provenance mismatch");
        auto bytes=ref(at+8,1,!present);
        if(present)need(blob_size(bytes)==size,"header association ByteBlob size mismatch");
        else need(!bytes,"absent header association has bytes");
    };
    switch(kind) {
    case 1: {
        section_at(40,1);need(u64(p,32)==hash(std::span(p).subspan(fixed[kind])),"ByteBlob content hash mismatch");
        need(u32(p,44)<=std::numeric_limits<uint64_t>::max()-snapshot,"snapshot byte overflow");snapshot+=u32(p,44);break;
    }
    case 2: {
        need(u64(p,32) && u64(p,40),"zero allocation generation/size");
        auto backing=ref(48,2,true);auto storage=u32(p,64);en(storage,1,5);zeros(p,68,4);provenance(72);
        need((storage==2)==bool(backing),"unproven allocation alias");
        if(backing)range(u64(p,56),u64(p,40),u64(block(backing,2),40));else zeros(p,56,8);break;
    }
    case 3:ref(32,2);en(u32(p,40),1,6);zeros(p,44,4);provenance(48);break;
    case 4: {
        provenance(96);
        auto resource=ref(32,3), previous=ref(48,4,true), bytes=ref(56,1,true);auto origin=u32(p,88);en(origin,1,5);zeros(p,92,4);
        need(u64(p,40)>0,"zero version number");
        auto old=latest_version.find(resource);
        if(old==latest_version.end())need(!previous && u64(p,40)==1,"invalid initial version");
        else need(previous==old->second && u64(p,40)>u64(block(previous,4),40) && u64(block(previous,4),32)==resource,"broken resource version chain");
        range(u64(p,64),u64(p,72),u64(block(u64(block(resource,3),32),2),40));
        need(u64(p,72)>0,"empty version range");
        if(origin<=2){need(bytes && !u64(p,80) && blob_size(bytes)==u64(p,72),"CPU version bytes/producer mismatch");if(origin==2)need(previous!=0,"CPU patch without previous");}
        else if(origin==5)need(!u64(p,80) && (!bytes || blob_size(bytes)==u64(p,72)),"unclassified version has invalid bytes/producer");
        else need(!bytes && u64(p,80)>seq,"GPU version must precede producer");
        uint64_t initialized_end=0;
        for(auto at:section_at(104,16)) {
            need(origin==5 && bytes,"initialized ranges require incomplete owned content");
            auto off=u64(p,at),length=u64(p,at+8);need(length && off>=initialized_end,"overlapping/empty initialized range");range(off,length,u64(p,72));initialized_end=off+length;
        }
        latest_version[resource]=id;break;
    }
    case 5: {
        en(u32(p,40),0,1);need(!(u32(p,44)&~7u) && u32(p,48)==sfr::shaders::translator_version,"shader policy/version mismatch");zeros(p,52,4);
        ref(56,1);ref(64,1,true);auto defaults=ref(72,1,true);
        if(defaults) {
            auto b=blob(defaults);need(u32(b,0)==1,"unknown shader defaults schema");auto n=u32(b,4);range(8,uint64_t(n)*24,b.size());size_t at=8;
            std::tuple<uint32_t,uint32_t,uint32_t> previous{};uint32_t previous_end=0;
            for(uint32_t i=0;i<n;++i) {
                range(at,24,b.size());auto len=u32(b,at+16),stage=u32(b,at),kind=u32(b,at+4),first=u32(b,at+8),count=u32(b,at+12);constant(stage,kind,first,count,len);
                auto key=std::tuple(stage,kind,first);need(!i || (previous<key && (std::get<0>(previous)!=stage || std::get<1>(previous)!=kind || first>=previous_end)),"overlapping/unsorted shader defaults");previous=key;previous_end=first+count;
                zeros(b,at+20,4);at+=24;range(at,len,b.size());at+=len;
            }
            need(at==b.size(),"trailing defaults bytes");
        }break;
    }
    case 6: {
        auto bytes=ref(40,1);provenance(48);need(u32(p,32)<=16 && u32(p,36)==12 && blob_size(bytes)==uint64_t(u32(p,32))*12,"invalid declaration elements");break;
    }
    case 7: {
        en(u32(p,136),0,1);zeros(p,140,4);
        auto vs=ref(32,5,u32(p,136)),ps=ref(40,5,u32(p,136));ref(48,6,true);en(u32(p,56),u32(p,136)?0:1,4);en(u32(p,60),0,1);
        need((!vs || u32(block(vs,5),40)==0) && (!ps || u32(block(ps,5),40)==1),"state shader stage mismatch");
        std::pair<uint32_t,uint32_t> prev{};bool first=true;
        for(auto at:section_at(104,16)) {
            auto width=u32(p,at+4);need(width==1 || width==4 || width==8,"invalid raw state width");auto key=std::pair(u32(p,at),width);
            need(first || prev<key,"unsorted/duplicate raw state");first=false;prev=key;
            if(width<8)need(u64(p,at+8)<(uint64_t(1)<<(8*width)),"raw state not zero extended");
        }
        prev={};first=true;
        for(auto at:section_at(120,16)) {
            auto field=u32(p,at),index=u32(p,at+4);en(field,1,48);auto key=std::pair(field,index);need(first || prev<key,"unsorted/duplicate state field");first=false;prev=key;
            auto value=u64(p,at+8);need(value<=UINT32_MAX,"canonical state not zero extended");
            auto limit=field<=8 || field==43?3u:field==40?23u:0u;need(index<=limit,"invalid state field index");
            if(field==1 || field==9 || field==10 || field==12 || field==26 || field==32 || field==33 || field==36 || field==37 || field==44 || field==45)en(uint32_t(value),0,1);
            if(field>=46)en(uint32_t(value),0,255);
        }break;
    }
    case 8: {
        std::pair<uint32_t,uint32_t> prev{};bool first=true;
        for(auto at:section_at(32,64)) {
            en(u32(p,at),0,1);en(u32(p,at+4),0,31);auto key=std::pair(u32(p,at),u32(p,at+4));need(first || prev<key,"unsorted/duplicate texture slot");first=false;prev=key;
            auto version=ref(at+8,4),view=ref(at+16,14);ref(at+24,15);zeros(p,at+56,8);
            need(u32(block(view,14),184) || u64(block(view,14),32)==version,"texture binding/view version mismatch");
            const auto& vp=block(view,14);need(u32(vp,184) || std::equal(p.begin()+at+32,p.begin()+at+56,vp.begin()+64),"effective texture fetch mismatch");
        }break;
    }
    case 9: {
        std::tuple<uint32_t,uint32_t,uint32_t> prev{};bool first=true;uint32_t previous_end=0;
        for(auto at:section_at(32,48)) {
            auto stage=u32(p,at),k=u32(p,at+4),start=u32(p,at+8),count=u32(p,at+12);auto n=u64(p,at+32);
            constant(stage,k,start,count,n);auto key=std::tuple(stage,k,start);
            need(first || (prev<key && (std::get<0>(prev)!=stage || std::get<1>(prev)!=k || start>=previous_end)),"overlapping/unsorted constants");
            first=false;prev=key;previous_end=start+count;
            auto bytes=ref(at+16,1);byte_range(bytes,u64(p,at+24),n);provenance(at+40);
        }
        for(auto at:section_at(48,32)) {
            const auto unit=u32(p,at+12);need(unit==4 || unit==64,"invalid raw constant unit");
            auto bytes=ref(at+24,1);need(u64(p,at+16) && blob_size(bytes)==uint64_t(std::popcount(u64(p,at+16)))*unit,"invalid raw constant write bytes");
        }
        break;
    }
    case 10: {
        ref(64,1,true);
        auto declaration=ref(32,6,true);std::set<uint32_t> instructions;
        for(auto at:section_at(40,56)) {
            need(instructions.insert(u32(p,at)).second,"duplicate vertex fetch instruction");en(u32(p,at+4),0,95);
            auto v=ref(at+8,4);version_range(v,u64(p,at+16),u64(p,at+24));en(u32(p,at+36),0,3);zeros(p,at+52,4);
            auto element=u32(p,at+48);if(element!=UINT32_MAX)need(declaration && element<u32(block(declaration,6),32),"dangling declaration element");
        }break;
    }
    case 11: {auto v=ref(32,4);version_range(v,u64(p,40),u64(p,48));need(u32(p,56)==2 || u32(p,56)==4,"invalid index width");en(u32(p,60),0,3);need(u64(p,48)%u32(p,56)==0,"partial index");break;}
    case 12: {
        std::set<uint32_t> slots;
        for(auto at:section_at(32,32)) {
            auto slot=u32(p,at),aspects=u32(p,at+4);en(slot,0,4);need(slots.insert(slot).second,"duplicate target slot");en(aspects,1,7);need(slot==4?!(aspects&1):aspects==1,"target slot/aspect mismatch");
            auto before=ref(at+8,4,true),after=ref(at+16,4),view=ref(at+24,16);
            if(before)need(u64(block(before,4),32)==u64(block(after,4),32),"target resource mismatch");
            need(u32(block(view,16),104) || (allocation(after)==u64(block(view,16),32) && (aspects&u32(block(view,16),80))==aspects),"target view storage/aspect mismatch");
        }break;
    }
    case 13: {
        for(auto at:section_at(32,48)) {
            auto alloc=ref(at,2,true);if(alloc)need(u64(p,at+16)<=u64(block(alloc,2),40),"provenance span outside allocation");
            en(u32(p,at+28),0,1);en(u32(p,at+32),0,3);need(!(u32(p,at+44)&~3u),"unknown provenance flags");
            if(!u32(p,at+32)){zeros(p,at+28,16);}else {auto count=u32(p,at+40),k=u32(p,at+32);constant(u32(p,at+28),k,u32(p,at+36),count,k==1?uint64_t(count)*16:k==2?uint64_t(count)*4:count/8);}
        }break;
    }
    case 14: {
        owned_header(168,52);en(u32(p,184),0,1);zeros(p,188,4);
        owned_header(192,24);
        for(auto at:{216u,232u}){auto address=u32(p,at),present=u32(p,at+4);need(present<=1 && bool(address)==bool(present),"texture capture presence/provenance mismatch");auto version=ref(at+8,4,!present);need(present || !version,"absent texture capture has version");}
        if(u32(p,184)){zeros(p,32,136);zeros(p,208,8);need(u32(p,172)==1 || u32(p,196)==1,"unclassified texture needs original header/fetch");break;}
        en(u32(p,208),0,1);need(int32_t(u32(p,212))>=-32 && int32_t(u32(p,212))<=31,"texture exponent adjustment outside signed six bits");
        auto base=ref(32,4),mip=ref(40,4,true);need(u32(p,88) && u32(p,92) && u32(p,96),"zero texture dimensions");
        if(u32(p,220))need(u64(p,224)==base,"texture base capture/version mismatch");if(mip && u32(p,236))need(u64(p,240)==mip,"texture mip capture/version mismatch");
        en(u32(p,108),0,3);en(u32(p,112),0,1);en(u32(p,128),1,4);need(u32(p,136) && u32(p,140),"empty texture mip/layer range");en(u32(p,144),0,1);zeros(p,148,4);
        need(u32(p,156)==uint64_t(u32(p,136))*u32(p,140),"texture mip/layer count mismatch");
        std::set<std::pair<uint32_t,uint32_t>> seen;
        for(auto at:section_at(152,48)) {
            auto level=u32(p,at),layer=u32(p,at+4);need(level>=u32(p,132) && uint64_t(level)-u32(p,132)<u32(p,136) && layer<u32(p,140),"invalid mip/layer");need(seen.emplace(level,layer).second,"duplicate mip layout");
            auto flags=u32(p,at+44);need(!(flags&~1u),"unknown mip flags");auto v=(flags&1) && mip?mip:base;auto off=u64(p,(flags&1)?56:48),local=u64(p,at+8);
            need(local<=UINT64_MAX-off,"mip offset overflow");version_range(v,off+local,u64(p,at+16));
            need(u32(p,at+24) && u32(p,at+28) && u32(p,at+32) && u32(p,at+36) && u32(p,at+40),"empty mip extent/pitch");
        }break;
    }
    case 15:zeros(p,100,4);break; // Remaining sampler words are raw Xenos values.
    case 16: {en(u32(p,104),0,1);zeros(p,108,4);owned_header(88,40);owned_header(112,8);
        if(u32(p,116))need(u32(p,92) && uint64_t(u32(p,88))+40==u32(p,112),"surface header tail provenance mismatch");
        if(u32(p,104)){zeros(p,32,56);need(u32(p,92)==1,"unclassified surface needs original header");break;}
        auto a=ref(32,2);range(u64(p,40),u64(p,48),u64(block(a,2),40));extent(p,56);en(u32(p,80),1,7);zeros(p,84,4);break;}
    case 17: {
        ref(32,12);section_at(40,16);provenance(72);en(u32(p,120),0,1);en(u32(p,124),0,255);break;
    }
    case 18: {
        auto source=ref(32,4),before=ref(40,4,true),after=ref(48,4),source_view=ref(56,16),destination_view=ref(64,14);
        if(before)need(u64(block(before,4),32)==u64(block(after,4),32),"resolve destination version mismatch");
        need(after!=before && u64(block(after,4),48)==before && u32(block(after,4),88)==4,"invalid resolve output version");
        if(u32(block(source_view,16),104) || u32(block(destination_view,14),184))need(!u32(p,136),"unclassified resolve cannot be verified");
        else need(allocation(source)==u64(block(source_view,16),32) && subresource(destination_view,u32(p,104),u32(p,108))==after,"resolve view/version mismatch");
        en(u32(p,100),0,4);en(u32(p,112),0,2);en(u32(p,116),1,7);en(u32(p,136),0,1);zeros(p,140,4);
        uint32_t prev=0;std::map<uint32_t,uint32_t> operands;
        for(auto at:section_at(144,16)) {
            auto loc=u32(p,at);need(loc>prev && ((loc>=3 && loc<=10) || loc==0x100 || (loc>=0x10000 && loc%4==0)),"invalid raw argument location/order");prev=loc;zeros(p,at+4,4);if(loc!=0x100)need(u64(p,at+8)<=UINT32_MAX,"raw argument width mismatch");
            if(loc==10 || loc==0x10064)operands[loc]=u32(p,at+8);
        }
        need(operands.size()==2,"missing Resolve operand raw arguments");
        for(auto [at,loc,size]:{std::tuple{160u,10u,16u},{176u,0x10064u,64u}}) {
            auto address=u32(p,at),present=u32(p,at+4),original=operands.at(loc);
            need(present<=1 && present==uint32_t(original!=0),"Resolve operand presence mismatch");
            need(address==(loc==10?(original&~15u):original),"Resolve operand provenance mismatch");
            auto bytes=ref(at+8,1,!present);
            if(present)need(blob_size(bytes)==size,"Resolve operand ByteBlob size mismatch");
            else need(!bytes,"absent Resolve operand has nonzero blob ID");
        }break;
    }
    case 19:
        need(u64(p,32)>0,"zero extent epoch");extent(p,40);extent(p,56);extent(p,72,true);need(u32(p,88)==1,"unknown frame timing policy");rates(p,92);en(u32(p,108),1,2);zeros(p,116,4);
        for(auto at:section_at(120,32)) {
            need(u32(p,at+4) && u32(p,at+4)%4==0 && u64(p,at+24)<=seq,"invalid callback operand/cutoff");zeros(p,at+20,4);
        }
        break;
    case 20: {
        auto v=ref(32,4),b=ref(40,1);byte_range(b,u64(p,48),u64(p,64));version_range(v,u64(p,56),u64(p,64));auto view=ref(72,14,true);
        if(view)need(subresource(view,u32(p,80),u32(p,84))==v,"upload view/version mismatch");else zeros(p,80,8);break;
    }
    case 21: {
        auto v=ref(32,4);version_range(v,u64(p,40),u64(p,48));auto view=ref(56,14,true);
        if(view)need(subresource(view,u32(p,64),u32(p,68))==v,"readback view/version mismatch");else zeros(p,64,8);break;
    }
    }
    need(end==p.size(),"trailing definition bytes");
    charge(256+uint64_t(deps.size())*16);
    t.definitions_.emplace(id,Definition{t.records_.size(),kind,deps});last_id=id;++definitions;++f.definitions;
    // The current record is not in records_ yet; registration checks follow insertion.
}

void Validator::packet() {
    const auto& p=r->payload;need(p.size()==128,"packet size must be 128");
    need(u64(p,0)==frame && u64(p,8)==seq+1 && r->sequence==seq+1,"packet frame/sequence mismatch");
    need(!ended,"packet after EndFrame");++seq;++packets;
    if(!f.first)f.first=seq;f.last=seq;
    auto kind=u32(p,16),flags=u32(p,20);en(kind,1,7);++f.counts[kind];
    need(kind==1 ? !(flags&~3u) : !flags,"unknown packet flags");
    if(kind!=1)zeros(p,64,64);
    auto batch=kind==1?120u:56u;need(u64(p,batch)>0,"zero capture batch ID");r->batches.push_back(batch);
    deps.clear();
    auto ticket_ref=[&](size_t at,bool optional=false) {
        auto id=u64(p,at);need((!id && optional) || tickets.contains(id),"missing ticket");r->tickets.push_back(at);return id;
    };
    auto prov=[&](size_t at){auto id=ref(at,13,true);use(id);};
    switch(kind) {
    case 1: {
        auto state=ref(32,7),bindings=ref(40,8),constants=ref(48,9),vertices=ref(56,10),indices=ref(64,11,true),targets=ref(72,12);
        need(u32(p,104)==1 && u32(p,108)<=2,"unsupported instance/restart mode");
        if(flags&1) {
            need(indices && u32(p,88)>0 && !u32(p,84) && !u32(p,92),"invalid indexed draw arguments");
            const auto& ix=block(indices,11);range(uint64_t(u32(p,96))*u32(ix,56),uint64_t(u32(p,88))*u32(ix,56),u64(ix,48));
            if(u32(p,108))need(u32(p,108)==(u32(ix,56)==2?1u:2u),"restart index width mismatch");
        } else need(!indices && !u32(p,88) && !u32(p,96) && !u32(p,100) && !u32(p,108),"invalid unindexed draw arguments");
        if((flags&3)==3)warn("indexed-UP entry semantics unverified");
        const auto& s=block(state,7);need(u64(s,48)==u64(block(vertices,10),32),"state/vertex declaration mismatch");
        const auto& vertex_set=block(vertices,10);
        if(flags&2)need(u64(vertex_set,64) && blob_size(u64(vertex_set,64))==uint64_t(u32(p,84))*u32(vertex_set,60),"UP operands/owned bytes mismatch");
        else zeros(vertex_set,56,16);
        std::set<std::pair<uint32_t,uint32_t>> used_textures;
        for(auto shader_at:{32u,40u}) {
            auto program=u64(s,shader_at);if(!program){warn("used shader absent/unclassified");continue;}const auto& sh=block(program,5);
            if(!u64(sh,64))warn("used shader reflection unresolved: program="+std::to_string(program));
            else {
                const auto& reflection=shader_uses.at(program);
                for(auto slot:reflection.textures)used_textures.emplace(u32(sh,40),slot);
                if(shader_at==32) {
                    const auto& v=block(vertices,10);need(u32(v,44)==reflection.instructions.size(),"vertex fetch/reflection count mismatch");
                    for(size_t i=0;i<reflection.instructions.size();++i){size_t at=u32(v,40)+i*56;need(u32(v,at)==reflection.instructions[i] && u32(v,at+4)==reflection.slots[i] && u32(v,at+32)==reflection.strides[i],"vertex fetch/reflection order or descriptor mismatch");}
                }
            }
        }
        const auto& binding=block(bindings,8);std::set<std::pair<uint32_t,uint32_t>> actual_textures;
        for(size_t at=u32(binding,32),end=at+u32(binding,44);at<end;at+=64)actual_textures.emplace(u32(binding,at),u32(binding,at+4));
        if(u64(s,32) && u64(s,40) && u64(block(u64(s,32),5),64) && u64(block(u64(s,40),5),64))need(actual_textures==used_textures,"texture binding/reflection slot mismatch");
        if(u32(s,56)==4)warn("patch topology unverified");
        std::map<std::pair<uint32_t,uint32_t>,uint32_t> values;
        for(size_t at=u32(s,120),end=at+u32(s,132);at<end;at+=16)values[{u32(s,at),u32(s,at+4)}]=u32(s,at+8);
        bool complete=true;auto required=[&](uint32_t field,uint32_t index=0){auto it=values.find({field,index});if(it==values.end()){complete=false;return 0u;}return it->second;};
        for(auto field:{9u,12u,24u,25u,26u,27u,28u,29u,30u,31u,32u,33u,36u,37u,39u,41u,42u,44u})required(field);
        if(required(9)) {required(10);required(11);}
        if(required(12)) {
            for(uint32_t field=13;field<=23;++field)required(field);
            if(required(45))for(uint32_t field=46;field<=48;++field)required(field);
        }
        if(required(33)){required(34);required(35);}
        if(required(37))required(38);
        auto clip=required(39);need(!(clip&~63u),"unknown clip plane enable bits");for(uint32_t plane=0;plane<6;++plane)if(clip&(1u<<plane))for(uint32_t c=0;c<4;++c)required(40,plane*4+c);
        const auto& ts=block(targets,12);
        for(size_t at=u32(ts,32),end=at+u32(ts,44);at<end;at+=32)if(u32(ts,at)<4){auto slot=u32(ts,at);required(8,slot);if(required(1,slot))for(uint32_t field=2;field<=7;++field)required(field,slot);}
        for(uint32_t c=0;c<4;++c)required(43,c);
        if(u32(s,136))warn("draw state unclassified: state="+std::to_string(state));
        if(!complete)warn("draw canonical enabled state incomplete: state="+std::to_string(state));
        use(state);use(bindings);use(constants);use(vertices);use(indices);target(targets);prov(112);break;
    }
    case 2: {
        auto targets=ref(32,12),payload=ref(40,17);need(u64(block(payload,17),32)==targets,"clear packet/payload targets mismatch");
        const auto& clear=block(payload,17);if(u32(clear,124)&0x30)warn("clear raster rectangle bits 0x30 unverified");
        // Payload owns the same target set; traverse its provenance separately.
        last_use[payload]=seq;use(u64(clear,72));target(targets);prov(48);break;
    }
    case 3: {
        auto recipe=ref(32,18);auto ticket=ticket_ref(40,true);const auto& rp=block(recipe,18);last_use[recipe]=seq;
        use(u64(rp,32));use(u64(rp,40));use(u64(rp,48),true);use(u64(rp,56));
        auto view=u64(rp,64);last_use[view]=seq;use(u64(block(view,14),32));use(u64(block(view,14),40));
        use(u64(block(view,14),176));use(u64(block(view,14),200));use(u64(block(view,14),224));use(u64(block(view,14),240));use(u64(rp,168));use(u64(rp,184));
        if(u32(block(view,14),184))warn("used texture view unclassified: view="+std::to_string(view));
        if(!u32(rp,136))warn("used resolve recipe is unverified: recipe="+std::to_string(recipe));
        if(ticket)need(requested.insert(ticket).second,"duplicate ticket request packet");prov(48);break;
    }
    case 4: {
        auto info=ref(32,19),image=ref(40,4);need(u32(block(image,4),88)>=3,"final image is not a GPU version");
        if(u32(block(info,19),124))warn("callback completion phase unverified");
        use(info);use(image);prov(48);ended=true;break;
    }
    case 5: {
        auto version=ref(32,4),recipe=ref(40,20),bytes=ref(48,1);const auto& rp=block(recipe,20);
        need(u64(rp,32)==version && u64(rp,40)==bytes,"upload packet/recipe mismatch");last_use[recipe]=seq;
        use(version,true);use(bytes);auto view=u64(rp,72);if(view)use(view);break;
    }
    case 6: {
        auto id=ticket_ref(32),recipe=ref(40,21);const auto& rp=block(recipe,21);const auto& tk=t.records_[tickets.at(id)].payload;
        need(u32(tk,64)==1 && u64(tk,8)==u64(rp,32) && u64(tk,40)==u64(block(u64(rp,32),4),64)+u64(rp,40) && u64(tk,48)==u64(rp,48),"readback ticket/recipe range mismatch");
        need(requested.insert(id).second,"duplicate readback request");use(recipe);prov(48);break;
    }
    case 7: {
        auto id=ref(32,0);need(u32(p,40)==t.definitions_.at(id).kind,"release kind mismatch");zeros(p,44,4);
        auto last=u64(p,48);need(last<seq && last>=last_use[id],"invalid release last-use sequence");released[id]=seq;break;
    }
    }
}

void Validator::ticket() {
    const auto& p=r->payload;need(p.size()==96,"ticket size mismatch");auto id=u64(p,0);need(id>last_ticket && !tickets.contains(id),"duplicate/nonmonotonic ticket ID");
    auto kind=u32(p,64);en(kind,1,6);need(u64(p,16)<=u64(p,24) && u64(p,24)<=seq,"ticket beyond published cutoff");
    deps.clear();auto version=ref(8,4,true),alloc=ref(32,2,true),control=ref(56,1,true);ref(80,13,true);
    need(u64(p,88)>0,"zero ticket capture batch");r->batches.push_back(88);r->tickets.push_back(0);
    if(kind==1) {
        need(version && alloc && !control,"readback ticket missing source");need(allocation(version)==alloc,"ticket allocation mismatch");
        range(u64(p,40),u64(p,48),u64(block(alloc,2),40));const auto& vp=block(version,4);
        need(u64(p,40)>=u64(vp,64),"ticket range precedes version");range(u64(p,40)-u64(vp,64),u64(p,48),u64(vp,72));
        need(u64(p,16)==u64(vp,80),"ticket producer dependency mismatch");use(version);zeros(p,68,12);
    } else {
        zeros(p,8,8);zeros(p,32,24);
        if(kind==2)need(!control,"callback control must be absent");else zeros(p,68,12);
        if(kind==4 || kind==5)need(control && blob_size(control)==31*4,"control payload must be 31 words");else need(!control,"unexpected completion control payload");
    }
    charge(192);tickets.emplace(id,t.records_.size());last_ticket=id;
}

void Validator::result() {
    const auto& p=r->payload;need(p.size()==32,"result size mismatch");auto id=u64(p,0);need(tickets.contains(id) && results.insert(id).second,"missing/duplicate result ticket");
    r->tickets.push_back(0);const auto& tk=t.records_[tickets.at(id)].payload;need(r->sequence==u64(tk,24),"result sequence/cutoff mismatch");
    auto status=u32(p,24);en(status,1,3);zeros(p,16,8);deps.clear();auto bytes=ref(8,1,true);
    if(status==1){need(!u32(p,28),"successful result has error");if(u32(tk,64)==1){block(u64(tk,8),4);block(u64(tk,32),2);need(bytes && blob_size(bytes)==u64(tk,48),"readback result byte length mismatch");}else need(!bytes,"unexpected result bytes");}
    else {need(u32(p,28) && !bytes,"failed result must carry error without bytes");warn("completion failed/cancelled: ticket="+std::to_string(id));}
}

Trace Validator::run(std::span<const uint8_t> input) {
    uint64_t offset=0,loc_frame=0,loc_seq=0;
    try {
        need(input.size()<=INT64_MAX,"file exceeds INT64_MAX");charge(input.size());
        // Encoding, decoded payloads and fixed registry overhead are all charged.
        charge(input.size());range(0,256,input.size());auto h=input.first(256);
        need(std::equal(h.begin(),h.begin()+8,"S2TRACE\0"),"invalid trace magic");
        need(u32(h,8)==1 && u32(h,12)==256 && u32(h,16)==gfx::contract::packet_schema,"unknown trace version/schema/header length");
        need(u32(h,20)==gfx::contract::block_schema,"unsupported block schema; expected 5 (schema 1 is incompatible; schema 2 is incompatible; schema 3 is incompatible; schema 4 is incompatible)");
        need(u32(h,24)==1 && u32(h,28)==7 && u32(h,128)==sfr::shaders::translator_version && u32(h,132)==1,"unknown/incomplete trace flags or shader/timing policy");
        for(auto at:{32u,64u,192u})need(std::any_of(h.begin()+at,h.begin()+at+32,[](auto v){return v!=0;}),"missing mandatory fingerprint");
        for(auto at:{152u,156u,160u,164u})need(u32(h,at)>0,"invalid initial extent");
        need(bool(u32(h,168))==bool(u32(h,172)),"invalid minimized window pair");rates(h,176);zeros(h,240,8);
        need(u64(h,232)>=1 && u64(h,232)<=(input.size()-256)/48,"impossible record count");need(u64(h,248)==hash(h.first(248)),"header checksum mismatch");
        t.header_.assign(h.begin(),h.end());offset=256;Hasher stream,frame_hash;uint64_t ordinal=0;bool footer=false;
        while(offset<input.size()) {
            range(offset,48,input.size());auto rh=input.subspan(size_t(offset),48);loc_frame=u64(rh,16);loc_seq=u64(rh,24);
            auto n=u64(rh,8);need(n<=gfx::contract::max_record_payload,"record payload exceeds maximum");
            range(offset+48,n,input.size());auto payload=input.subspan(size_t(offset+48),size_t(n));
            auto kind=u32(rh,0);en(kind,1,6);need(!u32(rh,4),"unknown record flags");
            need(u64(rh,32)==++ordinal && ordinal<=u64(h,232),"duplicate/out-of-order ordinal");
            need(u64(rh,40)==digest(rh.first(40),payload),"record checksum mismatch");
            charge(256);Record rec{kind,loc_frame,loc_seq,offset,Bytes(payload.begin(),payload.end()),{},{},{}};r=&rec;
            if(kind==5 || kind==6)need(!loc_frame,"global record has nonzero frame");
            else {need(loc_frame==frame,"noncontiguous/interleaved frame");f.id=frame;}
            if(kind==1 || kind==4 || kind==6)need(!loc_seq,"invalid nonpacket sequence sentinel");
            if(kind==1)definition();
            else if(kind==2)packet();
            else if(kind==4)ticket();
            else if(kind==5)result();
            else if(kind==3) {
                need(payload.size()==112 && ended && loc_seq==seq,"missing EndFrame/invalid frame closure");
                uint64_t count=0;for(auto v:f.counts)count+=v;
                need(u64(payload,0)==frame && u64(payload,8)==f.first && u64(payload,16)==f.last && u64(payload,24)==count && u64(payload,32)==f.definitions && u64(payload,40)==snapshot,"FrameEnd sequence/count/bytes mismatch");
                for(auto [k,at]:{std::pair{1u,48u},{2u,56u},{3u,64u},{5u,72u},{6u,80u},{7u,88u}})need(u64(payload,at)==f.counts[k],"FrameEnd kind count mismatch");
                need(f.counts[4]==1 && u64(payload,96)==frame_hash.value() && u32(payload,104)==1 && !u32(payload,108),"FrameEnd checksum/flags mismatch");
                f.snapshot_bytes=snapshot;t.frames_.push_back(f);f={};snapshot=0;ended=false;++frame;frame_hash.reset();
            } else {
                need(payload.size()==48 && !ended && !f.id,"footer with open frame");
                need(u64(payload,0)==ordinal && ordinal==u64(h,232) && u64(payload,8)==t.frames_.size() && u64(payload,16)==packets && u64(payload,24)==definitions,"footer count mismatch");
                need(u64(payload,32)==stream.value() && u32(payload,40)==1 && !u32(payload,44),"footer checksum/flags mismatch");
                need(results.size()==tickets.size(),"unfinished completion ticket");
                for(const auto& [id,index]:tickets)if(u32(t.records_[index].payload,64)==1)need(requested.contains(id),"readback ticket without request packet");
                for(const auto& [id,d]:t.definitions_)if(d.kind==4 && u64(t.records_[d.record].payload,80))need(produced.contains(id),"unfulfilled GPU producer sequence");
                need(offset+48+n==input.size(),"trailing bytes after footer");footer=true;
            }
            auto encoded=input.subspan(size_t(offset),size_t(48+n));
            if(kind!=6)stream.add(encoded);
            if(kind==1 || kind==2 || kind==4)frame_hash.add(encoded);
            charge(uint64_t(rec.refs.size()+rec.tickets.size()+rec.batches.size())*16);
            t.records_.push_back(std::move(rec));
            if(kind==1 && u32(payload,8)==5)shader(u64(payload,0));
            offset+=48+n;
        }
        need(footer,"missing/truncated footer");return std::move(t);
    } catch(const std::exception& e) {throw Error(e.what(),offset,loc_frame,loc_seq);}
}

Trace decode(std::span<const uint8_t> input,uint64_t budget) {return Validator(budget).run(input);}
Trace read(const std::filesystem::path& path,uint64_t budget) {
    std::ifstream in(path,std::ios::binary|std::ios::ate);if(!in)throw Error("cannot open trace",0,0,0);
    auto length=in.tellg();if(length<0 || uint64_t(length)>INT64_MAX || uint64_t(length)>budget/2)throw Error("trace exceeds file/memory budget",0,0,0);
    Bytes bytes(static_cast<size_t>(length));in.seekg(0);
    if(!in.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(bytes.size())))throw Error("trace read failed",0,0,0);
    return decode(bytes,budget);
}

Bytes encode(const Trace& t) {
    Bytes out=t.header();for(const auto& r:t.records()) {
        Bytes rh(48);put(rh,0,r.kind,4);put(rh,8,r.payload.size());put(rh,16,r.frame);put(rh,24,r.sequence);put(rh,32,(&r-t.records().data())+1);
        put(rh,40,digest(std::span(rh).first(40),r.payload));out.insert(out.end(),rh.begin(),rh.end());out.insert(out.end(),r.payload.begin(),r.payload.end());
    }return out;
}

std::string report(const Trace& t) {
    std::ostringstream out;out<<"verified: structurally complete; frames="<<t.frames().size()<<" records="<<t.records().size()<<"\n";
    out<<"derived: semantic replay "<<(t.replayable()?"eligible (offline validation only)":"unverified/blocked")<<"; renderer and real GP integration unverified\n";
    out<<"snapshot_bytes = newly defined ByteBlob bytes, not B capture copy counts/bytes/time\n";
    for(const auto& f:t.frames()) {
        uint64_t definition_bytes=0;std::set<uint64_t> relevant;std::vector<uint64_t> work;
        for(const auto& r:t.records())if(r.frame==f.id) {
            if(r.kind==1){definition_bytes+=r.payload.size();work.push_back(u64(r.payload,0));}
            else for(auto at:r.refs){auto id=u64(r.payload,at);if(id)work.push_back(id);}
        }
        while(!work.empty()){auto id=work.back();work.pop_back();if(!relevant.insert(id).second)continue;const auto& d=t.definitions().at(id);work.insert(work.end(),d.dependencies.begin(),d.dependencies.end());}
        out<<"frame="<<f.id<<" draw="<<f.counts[1]<<" clear="<<f.counts[2]<<" resolve="<<f.counts[3]<<" upload="<<f.counts[5]<<" readback="<<f.counts[6]<<" release="<<f.counts[7]<<" definitions="<<f.definitions<<" definition_bytes="<<definition_bytes<<" snapshot_bytes="<<f.snapshot_bytes<<"\n";
        for(auto id:relevant) {
            const auto& r=t.records()[t.definitions().at(id).record];
            const auto& p=r.payload;auto k=u32(p,8);
            if(k==4)out<<"  version id="<<id<<" resource="<<u64(p,32)<<" number="<<u64(p,40)<<" previous="<<u64(p,48)<<" origin="<<u32(p,88)<<" producer_sequence="<<u64(p,80)<<" bytes="<<u64(p,72)<<" writer="<<u64(p,96)<<" initialized_ranges="<<u32(p,108)<<"\n";
            if(k==5)out<<"  shader id="<<id<<" key="<<std::hex<<u64(p,32)<<std::dec<<" stage="<<u32(p,40)<<" options="<<u32(p,44)<<" reflection="<<u64(p,64)<<" translator="<<u32(p,48)<<"\n";
            if(k==18)for(auto [at,label]:{std::pair{160u,"vector"},{176u,"descriptor"}})out<<"  resolve id="<<id<<" "<<label<<" present="<<u32(p,at+4)<<" source_address=0x"<<std::hex<<u32(p,at)<<std::dec<<" blob="<<u64(p,at+8)<<"\n";
            if(k==14 || k==16) {
                auto at=k==14?168u:88u;
                out<<"  "<<(k==14?"texture":"surface")<<" header id="<<id<<" present="<<u32(p,at+4)<<" source_address=0x"<<std::hex<<u32(p,at)<<std::dec<<" blob="<<u64(p,at+8)<<"\n";
            }
            if(k==14)out<<"  texture view="<<id<<" unclassified="<<u32(p,184)<<" fetch_blob="<<u64(p,200)<<" base_capture="<<u64(p,224)<<" mip_capture="<<u64(p,240)<<" numeric_integer="<<u32(p,208)<<" exponent="<<int32_t(u32(p,212))<<"\n";
            if(k==16)out<<"  surface view="<<id<<" unclassified="<<u32(p,104)<<" header_tail_blob="<<u64(p,120)<<"\n";
            if(k==9)for(size_t at=u32(p,48),end=at+u32(p,60);at<end;at+=32)out<<"  raw_constant PC=0x"<<std::hex<<u32(p,at)<<" source=0x"<<u32(p,at+4)<<" mask=0x"<<u64(p,at+16)<<std::dec<<" base="<<u32(p,at+8)<<" unit="<<u32(p,at+12)<<" blob="<<u64(p,at+24)<<"\n";
            if(k==19)for(size_t at=u32(p,120),end=at+u32(p,132);at<end;at+=32)out<<"  callback type="<<u32(p,at)<<" routine=0x"<<std::hex<<u32(p,at+4)<<" context=0x"<<u32(p,at+8)<<std::dec<<" cutoff="<<u64(p,at+24)<<" phase=unverified\n";
            if(k==13)for(size_t at=u32(p,32),end=at+u32(p,44);at<end;at+=48)out<<"  writer allocation="<<u64(p,at)<<" guest_address=0x"<<std::hex<<u32(p,at+8)<<" PC=0x"<<u32(p,at+12)<<" LR=0x"<<u32(p,at+24)<<std::dec<<" bytes="<<u64(p,at+16)<<" flags="<<u32(p,at+44)<<"\n";
        }
    }
    for(const auto& s:t.unverified())out<<"unverified: "<<s<<"\n";
    out<<"unverified: external source/route/XEX/M14 manifest contents and capture adapter evidence\n";
    return out.str();
}

namespace {
std::vector<Bytes> canonical(const Trace& t) {
    std::map<uint64_t,uint64_t> ids,tickets,batches;uint64_t next=0,nt=0,nb=0;
    std::vector<Bytes> out;
    for(const auto& r:t.records()) {
        if(r.kind==3 || r.kind==6)continue;
        Bytes p=r.payload;
        if(r.kind==1){auto id=u64(p,0);ids[id]=++next;put(p,0,next);}
        if(r.kind==4)tickets[u64(p,0)]=++nt;
        for(auto at:r.refs){auto id=u64(p,at);if(id)put(p,at,ids.at(id));}
        for(auto at:r.tickets){auto id=u64(p,at);if(id)put(p,at,tickets.at(id));}
        for(auto at:r.batches){auto id=u64(p,at);if(!batches.contains(id))batches[id]=++nb;put(p,at,batches.at(id));}
        if(r.kind==1 && (u32(p,8)==14 || u32(p,8)==16))put(p,u32(p,8)==14?168:88,0,4);
        if(r.kind==1 && u32(p,8)==14)put(p,192,0,4);
        if(r.kind==1 && u32(p,8)==14){put(p,216,0,4);put(p,232,0,4);}
        if(r.kind==1 && u32(p,8)==16)put(p,112,0,4);
        if(r.kind==1 && u32(p,8)==10)put(p,56,0,4);
        if(r.kind==1 && u32(p,8)==9)for(size_t at=u32(p,48),end=at+u32(p,60);at<end;at+=32){put(p,at,0,4);put(p,at+4,0,4);}
        if(r.kind==1 && u32(p,8)==19)for(size_t at=u32(p,120),end=at+u32(p,132);at<end;at+=32){put(p,at+12,0,4);put(p,at+16,0,4);}

        if(r.kind==1 && u32(p,8)==18) {
            // Operand addresses are provenance; owned bytes carry the semantics.
            put(p,160,0,4);put(p,176,0,4);
            for(size_t at=u32(p,144),end=at+u32(p,156);at<end;at+=16)if(u32(p,at)==10 || u32(p,at)==0x10064)put(p,at+8,0);
            for(auto at:{168u,184u}) {
                auto id=u64(r.payload,at);put(p,at,0);
                if(id) {
                    const auto& bytes=t.records()[t.definitions().at(id).record].payload;
                    p.insert(p.end(),bytes.begin()+u32(bytes,40),bytes.end());
                }
            }
        }
        if(r.kind==2){put(p,24,0,4);put(p,28,0,4);}
        size_t end=p.size();p.resize(end+20);put(p,end,r.kind,4);put(p,end+4,r.frame);put(p,end+12,r.sequence);
        out.push_back(std::move(p));
    }return out;
}
}
std::string compare(const Trace& a,const Trace& b) {
    auto ah=a.header(),bh=b.header();
    for(auto [at,n,label]:{std::tuple{32u,32u,"XEX"},{64u,32u,"build/source"},{96u,32u,"M14"},{192u,32u,"route/input"},{28u,4u,"shader options"},{128u,24u,"shader/translator/compiler/cache policy"},{152u,40u,"extent/timing policy"},{224u,8u,"input seed"}}) {
        if(!std::equal(ah.begin()+at,ah.begin()+at+n,bh.begin()+at))return std::string("incompatible: ")+label;
    }
    auto shader_policy=[](const Trace& t){std::vector<uint32_t> p;for(const auto& [id,d]:t.definitions())if(d.kind==5){const auto& b=t.records()[d.record].payload;for(auto at:{40u,44u,48u})p.push_back(u32(b,at));}return p;};
    if(shader_policy(a)!=shader_policy(b))return "incompatible: per-program shader stage/options/translator policy";
    auto ca=canonical(a),cb=canonical(b);
    struct View {
        std::vector<const Record*> operations;
        std::vector<size_t> operation_bytes,definition_bytes;
        std::vector<uint64_t> definition_ids;
        std::map<uint64_t,size_t> ids;
    };
    auto view=[](const Trace& t) {
        View v;size_t at=0;
        for(const auto& r:t.records())if(r.kind!=3 && r.kind!=6) {
            if(r.kind==1){auto id=u64(r.payload,0);v.ids[id]=v.definition_bytes.size();v.definition_bytes.push_back(at);v.definition_ids.push_back(id);}
            else {v.operations.push_back(&r);v.operation_bytes.push_back(at);}++at;
        }return v;
    };
    auto av=view(a),bv=view(b);size_t i=0;std::string detail;
    for(;i<av.operations.size() && i<bv.operations.size();++i) {
        if(ca[av.operation_bytes[i]]!=cb[bv.operation_bytes[i]])break;
        std::vector<size_t> work;std::set<size_t> seen;
        for(auto at:av.operations[i]->refs){auto id=u64(av.operations[i]->payload,at);if(id)work.push_back(av.ids.at(id));}
        while(!work.empty()) {
            auto index=work.back();work.pop_back();if(!seen.insert(index).second)continue;
            if(index>=bv.definition_bytes.size() || ca[av.definition_bytes[index]]!=cb[bv.definition_bytes[index]]) {
                detail=" definition_creation="+std::to_string(index+1);break;
            }
            const auto& d=a.definitions().at(av.definition_ids[index]);for(auto dep:d.dependencies)work.push_back(av.ids.at(dep));
        }
        if(!detail.empty())break;
    }
    if(i==av.operations.size() && i==bv.operations.size()) {
        // Unused diagnostic definitions still belong to the declared capture.
        if(ca==cb)return {};
        return "semantic definition/lifetime divergence outside used operations (PC/LR unavailable)";
    }
    std::ostringstream out;out<<"first semantic divergence operation="<<i+1<<detail;
    for(auto [v,label]:{std::pair{&av,"left"},std::pair{&bv,"right"}}) {
        if(i>=v->operations.size()){out<<" "<<label<<" EOF";continue;}
        const auto& r=*v->operations[i];out<<" "<<label<<" offset="<<r.offset<<" frame="<<r.frame<<" sequence="<<r.sequence;
        if(r.kind==2)out<<" PC=0x"<<std::hex<<u32(r.payload,24)<<" LR=0x"<<u32(r.payload,28)<<std::dec;
    }return out.str();
}
}
