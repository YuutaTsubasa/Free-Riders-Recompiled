// SPDX-License-Identifier: GPL-3.0-or-later
#include "registry.h"
#include <algorithm>

namespace core::capture {
namespace {
void need(bool ok, const char* message) { if(!ok)throw std::runtime_error(message); }
}
// Only the owner changes reference counts; retained leases keep the pool alive.
struct Registry::Storage {
    std::pmr::unsynchronized_pool_resource pool;
    std::pmr::unordered_map<uint64_t,BlockPtr> blocks{&pool};
    std::vector<BlockPtr> pending;
    Block* garbage=nullptr;
    uint64_t used=0,block_bytes=0,blob_bytes=0,count=0,epoch=0;
    static void retain(BlockPtr b) noexcept { if(b)++const_cast<Block*>(b.get())->references; }
    void release(BlockPtr b) noexcept {
        if(!b)return;
        auto value=const_cast<Block*>(b.get());
        if(!--value->references && !value->queued){value->garbage_next=garbage;garbage=value;value->queued=true;}
    }
    uint64_t collect() {
        for(auto b:pending)release(b);
        pending.clear();uint64_t reclaimed=0;
        while(garbage) {
            BlockPtr b{garbage};garbage=garbage->garbage_next;const_cast<Block*>(b.get())->queued=false;if(b->references)continue;
            for(auto dep:b->dependencies)release(dep);
            for(auto span:b->spans)release(span.block);
            const auto h=b->header();const auto charge=b->charge;
            used-=charge;block_bytes-=charge;--count;++reclaimed;
            if(h.kind==c::BlockKind::byte_blob)blob_bytes-=b->bytes.size()-sizeof(c::ByteBlob);
            blocks.erase(h.id);
            std::destroy_at(const_cast<Block*>(b.get()));pool.deallocate(const_cast<Block*>(b.get()),charge,alignof(Block));
        }
        return reclaimed;
    }
};
struct Registry::Frame final : m6::Lease {
    Storage& storage;
    std::vector<BlockPtr> roots,work;
    mutable std::map<uint64_t,std::vector<std::byte>> contiguous;
    Frame(uint64_t id,Storage& storage):m6::Lease(id,{}),storage(storage) {}
    ~Frame() { for(auto b:roots)storage.release(b); }
    BlockPtr find(uint64_t key) const {
        const auto it=storage.blocks.find(key);
        return it!=storage.blocks.end() && it->second->defined==id?it->second:BlockPtr{};
    }
    std::span<const std::byte> block(uint64_t key,c::BlockKind kind) const override {
        auto b=find(key);need(b && b->header().kind==kind,"missing/wrong-kind capture definition");
        if(b->header().byte_length==b->bytes.size())return b->bytes;
        auto [cached,inserted]=contiguous.try_emplace(key);
        if(inserted)try {cached->second=materialize(b);} catch(...) {contiguous.erase(cached);throw;}
        return cached->second;
    }
    uint64_t define(std::span<const BlockPtr> input,uint64_t budget) {
        uint64_t imported=0;
        for(auto b:input) {
            if(!b || b->defined==id)continue;
            roots.push_back(b);Storage::retain(b);work.push_back(b);
            while(!work.empty()) {
                auto ref=work.back();work.pop_back();if(ref->defined==id)continue;
                need(ref->charge<=budget,"capture frame definition capacity exceeded");
                const_cast<Block*>(ref.get())->defined=id;++imported;
                for(auto dep:ref->dependencies)if(dep->defined!=id)work.push_back(dep);
                for(auto span:ref->spans)if(span.block->defined!=id)work.push_back(span.block);
            }
        }
        return imported;
    }
};
struct Registry::Lease final : m6::Lease {
    std::shared_ptr<Storage> storage;
    std::map<uint64_t,BlockPtr> definitions;
    mutable std::map<uint64_t,std::vector<std::byte>> contiguous;
    Lease(uint64_t id,m6::Bytes charge,std::shared_ptr<Storage> pool,std::map<uint64_t,BlockPtr> source)
        :m6::Lease(id,charge),storage(std::move(pool)),definitions(std::move(source)) {}
    std::span<const std::byte> block(uint64_t id,c::BlockKind kind) const override {
        auto it=definitions.find(id);
        need(it!=definitions.end() && it->second->header().kind==kind,"missing/wrong-kind capture definition");
        auto b=it->second;if(b->header().byte_length==b->bytes.size())return b->bytes;
        auto [cached,inserted]=contiguous.try_emplace(id);
        if(inserted)try {cached->second=materialize(b);} catch(...) {contiguous.erase(cached);throw;}
        return cached->second;
    }
};
Registry::Registry(uint64_t budget):budget_(budget),collection_limit_(budget-budget/4),storage_(std::make_shared<Storage>()) {}
Registry::~Registry()=default;
Registry::Registry(Registry&&) noexcept=default;
Registry& Registry::operator=(Registry&& other) noexcept {
    // Retire the frame before replacing the pool that backs it.
    if(this!=&other){std::destroy_at(this);std::construct_at(this,std::move(other));}return *this;
}
uint64_t Registry::live_bytes() const {return storage_->used;}
uint64_t Registry::live_block_bytes() const {return storage_->block_bytes;}
uint64_t Registry::live_blob_bytes() const {return storage_->blob_bytes;}
uint64_t Registry::live_blocks() const {return storage_->count;}
bool Registry::collection_due() const {return storage_->used>collection_limit_;}
bool Registry::contains(uint64_t id) const {return bool(find(id));}
BlockPtr Registry::find(uint64_t id) const {
    const auto it=storage_->blocks.find(id);return it==storage_->blocks.end()?BlockPtr{}:it->second;
}
BlockPtr Registry::add(c::BlockKind kind,std::span<const std::byte> fixed,std::span<const std::byte> tail,std::span<const BlockPtr> deps) {
    return store(kind,fixed,tail,deps,{});
}
BlockPtr Registry::store(c::BlockKind kind,std::span<const std::byte> fixed,std::span<const std::byte> tail,std::span<const BlockPtr> deps,std::span<const Block::Span> spans) {
    need(fixed.size()>=sizeof(c::BlockHeader) && fixed.size()<=c::max_record_payload && tail.size()<=c::max_record_payload-fixed.size(),"capture definition size");
    need(next_!=UINT64_MAX,"capture definition ID exhaustion");
    const auto size=fixed.size()+tail.size();
    need(kind!=c::BlockKind::byte_blob || size>=sizeof(c::ByteBlob),"short capture blob definition");
    const auto dep_offset=(sizeof(Block)+alignof(BlockPtr)-1)&~(alignof(BlockPtr)-1);
    const auto span_offset=(dep_offset+deps.size_bytes()+alignof(Block::Span)-1)&~(alignof(Block::Span)-1);
    const auto byte_offset=span_offset+spans.size_bytes();
    const auto charge=byte_offset+size;
    need(charge<=budget_ && storage_->used<=budget_-charge,"capture registry capacity exceeded");
    auto allocation=static_cast<std::byte*>(storage_->pool.allocate(charge,alignof(Block)));
    auto b=std::construct_at(reinterpret_cast<Block*>(allocation));
    auto owned_deps=reinterpret_cast<BlockPtr*>(allocation+dep_offset);
    auto owned_spans=reinterpret_cast<Block::Span*>(allocation+span_offset);
    auto owned_bytes=allocation+byte_offset;
#if CORE_CAPTURE_MODE >= 2
    const auto copy_start=std::chrono::steady_clock::now();
#endif
    std::copy(fixed.begin(),fixed.end(),owned_bytes);std::copy(tail.begin(),tail.end(),owned_bytes+fixed.size());
    auto dep_end=owned_deps;for(auto dep:deps)if(dep)std::construct_at(dep_end++,dep);
    std::uninitialized_copy(spans.begin(),spans.end(),owned_spans);
    c::BlockHeader h{next_+1,kind,c::block_schema,size,uint32_t(fixed.size()),0};std::memcpy(owned_bytes,&h,sizeof(h));
    b->bytes={owned_bytes,size};b->dependencies={owned_deps,size_t(dep_end-owned_deps)};b->spans={owned_spans,spans.size()};b->charge=charge;
    // New blocks own one temporary reference until the next owner boundary.
    try {storage_->pending.push_back({b});storage_->blocks.emplace(h.id,BlockPtr{b});}
    catch(...) {if(!storage_->pending.empty() && storage_->pending.back().get()==b)storage_->pending.pop_back();storage_->pool.deallocate(b,charge,alignof(Block));throw;}
    for(auto dep:b->dependencies)Storage::retain(dep);
    for(auto span:b->spans)Storage::retain(span.block);
    storage_->used+=charge;++storage_->count;++next_;
    storage_->block_bytes+=charge;
    if(kind==c::BlockKind::byte_blob)storage_->blob_bytes+=size-sizeof(c::ByteBlob);
#if CORE_CAPTURE_MODE >= 2
    copy_bytes+=size;copy_count+=!fixed.empty()+!tail.empty();largest_copy=std::max<uint64_t>(largest_copy,std::max(fixed.size(),tail.size()));
    largest_copy_ms=std::max(largest_copy_ms,std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-copy_start).count());
#endif
    b->replayable=std::all_of(b->dependencies.begin(),b->dependencies.end(),[](const auto& dep){return !dep || dep->replayable;});
    auto scalar=[&](size_t at){uint32_t v;need(at+4<=b->bytes.size(),"short capture definition");std::memcpy(&v,b->bytes.data()+at,4);return v;};
    if((kind==c::BlockKind::allocation && scalar(64)==5) ||
       (kind==c::BlockKind::resource_version && scalar(88)==5) ||
       (kind==c::BlockKind::state && scalar(136)) ||
       (kind==c::BlockKind::texture_view && scalar(184)) ||
       (kind==c::BlockKind::surface_view && scalar(104)))b->replayable=false;
    if(kind==c::BlockKind::shader_program) {
        c::ShaderProgram shader;need(b->bytes.size()>=sizeof(shader),"short capture shader");std::memcpy(&shader,b->bytes.data(),sizeof(shader));
        if(!shader.reflection.value)b->replayable=false;
    }
    if(!b->replayable) {
        for(auto dep:b->dependencies)if(dep->unclassified){b->unclassified=dep->unclassified;break;}
        if(kind==c::BlockKind::resource_version){c::ResourceVersion v;std::memcpy(&v,b->bytes.data(),sizeof(v));b->unclassified=v.resource.value;}
        if(!b->unclassified)b->unclassified=h.id;
    }
    return {b};
}
BlockPtr Registry::blob(std::span<const std::byte> bytes) {
    c::ByteBlob b{};return section(c::BlockKind::byte_blob,b,&c::ByteBlob::bytes,bytes);
}
bool Registry::matches(BlockPtr b,uint32_t offset,std::span<const std::byte> current) const {
    if(!b)return false;
    if(b->header().byte_length==b->bytes.size()) {
        auto old=core::capture::blob(b);return offset<=old.size() && current.size()<=old.size()-offset && std::equal(current.begin(),current.end(),old.begin()+offset);
    }
    const auto end=uint64_t(offset)+current.size();uint64_t covered=offset;
    auto first_span=std::lower_bound(b->spans.begin(),b->spans.end(),offset,[](const auto& span,uint32_t at){return uint64_t(span.offset)+span.length<=at;});
    for(auto it=first_span;it!=b->spans.end();++it) {
        const auto& span=*it;
        if(span.offset>=end)break;
        const auto first=std::max<uint64_t>(offset,span.offset),last=std::min<uint64_t>(end,uint64_t(span.offset)+span.length);
        if(first>=last)continue;
        if(first!=covered)return false;
        auto source=core::capture::blob(span.block);const auto begin=uint64_t(span.source)+first-span.offset;
        need(begin<=source.size() && last-first<=source.size()-begin,"invalid capture comparison span");
        if(!std::equal(current.begin()+first-offset,current.begin()+last-offset,source.begin()+begin))return false;
        covered=last;
        if(covered==end)return true;
    }
    return covered==end;
}
BlockPtr Registry::patch(BlockPtr prior,uint32_t length,uint32_t offset,std::span<const std::byte> bytes) {
    need(offset<=length && bytes.size()<=length-offset,"capture patch range");
    need(uint64_t(length)+sizeof(c::ByteBlob)<=c::max_record_payload,"capture blob extent");
    if(offset==0 && bytes.size()==length)return blob(bytes);
    Block::Span whole{};std::span<const Block::Span> spans;
    // shortcut: patches copy span metadata; use a page tree if fragmentation dominates the new profile.
    if(prior) {
        c::ByteBlob old;need(prior->bytes.size()>=sizeof(old),"short capture patch source");std::memcpy(&old,prior->bytes.data(),sizeof(old));
        need(old.header.kind==c::BlockKind::byte_blob && old.bytes.byte_length==length,"capture patch source length");
        if(old.header.byte_length==prior->bytes.size()){whole={0,0,length,prior};spans={&whole,1};}
        else spans=prior->spans;
    }
    const uint32_t end=offset+uint32_t(bytes.size());
    auto& updated=patch_scratch_;updated.clear();updated.reserve(spans.size()+2);
    for(auto span:spans) {
        const uint32_t last=span.offset+span.length;
        if(last<=offset || span.offset>=end){updated.push_back(std::move(span));continue;}
        if(span.offset<offset)updated.push_back({span.offset,span.source,offset-span.offset,span.block});
        if(last>end)updated.push_back({end,span.source+end-span.offset,last-end,span.block});
    }
    if(!bytes.empty()) {
        auto at=std::lower_bound(updated.begin(),updated.end(),offset,[](const auto& span,uint32_t offset){return span.offset<offset;});
        updated.insert(at,{offset,0,uint32_t(bytes.size()),blob(bytes)});
    }
    c::ByteBlob b{};b.bytes={sizeof(b),length,1,length};
    auto result=store(c::BlockKind::byte_blob,std::as_bytes(std::span(&b,1)),{},{},updated);
    // Only the native representation is segmented; the public block remains a complete ByteBlob.
    auto writable=const_cast<Block*>(result.get());auto h=writable->header();h.byte_length=sizeof(b)+uint64_t(length);std::memcpy(const_cast<std::byte*>(writable->bytes.data()),&h,sizeof(h));
    return result;
}
std::vector<std::byte> materialize(const BlockPtr& b) {
    const auto h=b->header();if(h.byte_length==b->bytes.size())return {b->bytes.begin(),b->bytes.end()};
    need(h.kind==c::BlockKind::byte_blob && h.byte_length<=c::max_record_payload && b->bytes.size()==sizeof(c::ByteBlob),"invalid segmented capture blob");
    std::vector<std::byte> result(size_t(h.byte_length));std::copy(b->bytes.begin(),b->bytes.end(),result.begin());
    for(const auto& span:b->spans) {
        auto source=blob(span.block);
        need(span.offset<=result.size()-sizeof(c::ByteBlob) && span.length<=result.size()-sizeof(c::ByteBlob)-span.offset && span.source<=source.size() && span.length<=source.size()-span.source,"invalid capture segment");
        std::copy_n(source.begin()+span.source,span.length,result.begin()+sizeof(c::ByteBlob)+span.offset);
    }
    return result;
}
std::span<const std::byte> blob(const BlockPtr& b) {
    need(b && b->header().kind==c::BlockKind::byte_blob && b->bytes.size()>=sizeof(c::ByteBlob),"invalid owned blob");
    c::ByteBlob v;std::memcpy(&v,b->bytes.data(),sizeof(v));
    need(v.bytes.offset<=b->bytes.size() && v.bytes.byte_length<=b->bytes.size()-v.bytes.offset,"invalid owned blob range");
    return std::span(b->bytes).subspan(v.bytes.offset,v.bytes.byte_length);
}
m6::LeasePtr Registry::lease(std::span<const BlockPtr> roots) {
    need(batch_!=UINT64_MAX,"capture lease ID exhaustion");
    std::map<uint64_t,BlockPtr> definitions;std::vector<BlockPtr> work(roots.begin(),roots.end());uint64_t bytes=0;
    while(!work.empty()) {
        auto b=work.back();work.pop_back();if(!b || definitions.contains(id(b)))continue;
        need(b->header().byte_length<=budget_-bytes,"capture lease capacity exceeded");bytes+=b->header().byte_length;
        definitions.emplace(id(b),b);work.insert(work.end(),b->dependencies.begin(),b->dependencies.end());
        for(auto span:b->spans)work.push_back(span.block);
    }
    auto lease=std::make_shared<Lease>(++batch_,m6::Bytes{bytes,0,0},storage_,std::move(definitions));
    leases_.push_back({lease,{roots.begin(),roots.end()}});
    for(auto b:roots)Storage::retain(b);
    return lease;
}
Registry::Resource Registry::create(uint32_t address,uint32_t length,uint64_t generation,c::ResourceKind kind,c::StorageKind storage,BlockPtr backing,uint64_t backing_offset) {
    need(length && generation,"capture resource needs lifetime and size");
    c::Allocation a{};a.generation=generation;a.byte_length=length;a.storage=storage;
    if(backing){
        need(backing->header().kind==c::BlockKind::allocation && backing->bytes.size()>=sizeof(c::Allocation),"capture alias backing kind/size");
        c::Allocation original;std::memcpy(&original,backing->bytes.data(),sizeof(original));
        need(original.generation==generation && original.storage!=c::StorageKind::unclassified && backing_offset<=original.byte_length && length<=original.byte_length-backing_offset,"unproven capture alias lifetime/range");
        a.storage=c::StorageKind::verified_alias;a.backing={id(backing)};a.backing_offset=backing_offset;
    }
    Resource r{generation,address,length};r.allocation=add(c::BlockKind::allocation,a,{backing});
    c::Resource resource{};resource.allocation={id(r.allocation)};resource.kind=kind;
    r.resource=add(c::BlockKind::resource,resource,{r.allocation});
    c::ResourceVersion v{};v.resource={id(r.resource)};v.version=1;v.byte_length=length;v.origin=c::ContentOrigin::unclassified;
    r.version=add(c::BlockKind::resource_version,v,{r.resource});return r;
}
void Registry::begin(Resource& r,uint64_t generation) {
    need(r.generation==generation,"capture writer has stale generation");++r.writers;
}
void Registry::check(const Resource& r,uint64_t generation,uint32_t offset,uint32_t length) const {
    need(r.generation==generation,"capture has stale allocation generation");
    need(!r.writers,"capture resource has active writer");
    need(offset<=r.length && length<=r.length-offset,"capture range outside allocation");
}
void Registry::complete(Resource& r,uint64_t generation,uint32_t offset,std::span<const std::byte> bytes,uint32_t pc,uint32_t lr,bool complete_content) {
    need(r.generation==generation && r.writers,"capture completion without matching writer/lifetime");
    need(offset<=r.length && bytes.size()<=r.length-offset,"capture writer range outside allocation");
    need(r.writers==1,"capture completion while another writer is active");
    // Partial initialization cannot establish the untouched bytes.
    if(complete_content)r.initialized_ranges.emplace_back(offset,uint32_t(offset+bytes.size()));
    std::sort(r.initialized_ranges.begin(),r.initialized_ranges.end());
    std::vector<std::pair<uint32_t,uint32_t>> merged;
    for(auto range:r.initialized_ranges) {
        if(!merged.empty() && range.first<=merged.back().second)merged.back().second=std::max(merged.back().second,range.second);
        else merged.push_back(range);
    }
    r.initialized_ranges=std::move(merged);
    r.initialized=r.initialized_ranges.size()==1 && r.initialized_ranges[0]==std::pair(0u,r.length);
    c::ResourceVersion current;std::memcpy(&current,r.version->bytes.data(),sizeof(current));
    auto prior=std::find_if(r.version->dependencies.begin(),r.version->dependencies.end(),[&](const auto& b){return id(b)==current.bytes.value;});
    const auto previous=prior==r.version->dependencies.end()?BlockPtr{}:*prior;
    auto owned=patch(previous,r.length,offset,bytes);
    // GPU versions have no CPU payload; keep a separate observation to detect later direct stores.
    r.cpu_observation=r.cpu_observation && r.cpu_observation!=previous?patch(r.cpu_observation,r.length,offset,bytes):owned;
    {
        c::ProvenanceRange range{};range.allocation={id(r.allocation)};range.source_guest_address=r.address+offset;range.byte_length=bytes.size();range.producer_pc=pc;range.caller_lr=lr;
        auto provenance=section(c::BlockKind::provenance,c::Provenance{},&c::Provenance::ranges,std::span<const c::ProvenanceRange>(&range,1),{r.allocation});
        c::ResourceVersion old;std::memcpy(&old,r.version->bytes.data(),sizeof(old));
        c::ResourceVersion v{};v.resource={id(r.resource)};v.version=old.version+1;need(old.version!=UINT64_MAX,"capture resource version exhausted");
        v.bytes={id(owned)};v.byte_length=r.length;
        v.origin=r.initialized?c::ContentOrigin::cpu_snapshot:c::ContentOrigin::unclassified;
        v.writer={id(provenance)};
        // Spans own their leaf bytes directly, never a chain of prior versions.
        std::vector<c::InitializedRange> ranges;
        if(!r.initialized)for(auto [first,end]:r.initialized_ranges)ranges.push_back({first,end-first});
        r.version=section(c::BlockKind::resource_version,v,&c::ResourceVersion::initialized_ranges,std::span<const c::InitializedRange>(ranges),{r.resource,owned,provenance,r.cpu_observation!=owned?r.cpu_observation:BlockPtr{}});
    }
    --r.writers;
}
const m6::Lease& Registry::synchronous_lease(std::span<const BlockPtr> roots) {
    if(!frame_) {need(batch_!=UINT64_MAX,"capture lease ID exhaustion");frame_=std::make_unique<Frame>(++batch_,*storage_);}
    [[maybe_unused]] const auto imported=frame_->define(roots,budget_);
#if CORE_CAPTURE_MODE >= 2
    definitions_imported+=imported;
#endif
    return *frame_;
}
void Registry::retire_lease() {} // Definitions remain available until the frame retires.
void Registry::end_frame(std::span<const BlockPtr> roots) {frame_.reset();collect(roots);}
void Registry::collect(std::span<const BlockPtr> roots) {
    need(storage_->epoch!=UINT64_MAX,"capture reclamation epoch exhausted");const auto epoch=++storage_->epoch;
    next_roots_.clear();next_roots_.reserve(roots.size());
    for(auto ref:roots) {
        if(!ref || ref->marked==epoch)continue;
        auto b=const_cast<Block*>(ref.get());b->marked=epoch;next_roots_.push_back(ref);
        if(!b->persistent){Storage::retain(ref);b->persistent=true;}
    }
    for(auto ref:roots_)if(ref->marked!=epoch){const_cast<Block*>(ref.get())->persistent=false;storage_->release(ref);}
    roots_.swap(next_roots_);
    std::erase_if(leases_,[&](const auto& held) {
        if(!held.lease.expired())return false;
        for(auto b:held.roots)storage_->release(b);return true;
    });
    [[maybe_unused]] const auto reclaimed=storage_->collect();
#if CORE_CAPTURE_MODE >= 2
    blocks_reclaimed+=reclaimed;
#endif
    collection_limit_=storage_->used+(budget_-storage_->used)/2;
}

void Registry::share(Resource& r,const Resource& source) {
    need(r.generation==source.generation && r.address==source.address && r.length==source.length && !r.writers,"capture alias lifetime/range");
    c::ResourceVersion v;std::memcpy(&v,source.version->bytes.data(),sizeof(v));
    c::ResourceVersion old;std::memcpy(&old,r.version->bytes.data(),sizeof(old));need(old.version!=UINT64_MAX,"capture alias version exhausted");
    v.header={};v.resource={id(r.resource)};v.version=old.version+1;v.previous={};
    std::vector<BlockPtr> deps(source.version->dependencies.begin(),source.version->dependencies.end());deps[0]=r.resource;
    auto tail=std::span(source.version->bytes).subspan(sizeof(v));
    r.version=add(c::BlockKind::resource_version,std::as_bytes(std::span(&v,1)),tail,std::move(deps));
    r.initialized=source.initialized;r.initialized_ranges=source.initialized_ranges;
    r.cpu_observation=source.cpu_observation;
}
BlockPtr Registry::gpu(Resource& r,uint64_t sequence,c::ContentOrigin origin) {
    need(!r.writers,"GPU write while CPU writer is active");
    c::ResourceVersion old;std::memcpy(&old,r.version->bytes.data(),sizeof(old));
    c::ResourceVersion v{};v.resource={id(r.resource)};v.version=old.version+1;need(old.version!=UINT64_MAX,"capture resource version exhausted");
    v.byte_length=r.length;v.producer_sequence=sequence;v.origin=origin;
    auto before=r.version;r.version=add(c::BlockKind::resource_version,v,{r.resource,r.cpu_observation});
    r.initialized=false;r.initialized_ranges.clear();return before;
}
void Registry::invalidate(Resource& r) {
    c::ResourceVersion old;std::memcpy(&old,r.version->bytes.data(),sizeof(old));
    if(old.origin==c::ContentOrigin::unclassified && !old.bytes.value)return;
    need(!r.writers && old.version!=UINT64_MAX,"capture invalidation has active writer/exhausted version");
    c::ResourceVersion v{};v.resource={id(r.resource)};v.version=old.version+1;v.byte_length=r.length;v.origin=c::ContentOrigin::unclassified;
    r.version=add(c::BlockKind::resource_version,v,{r.resource,r.cpu_observation});r.initialized=false;r.initialized_ranges.clear();
}
void Null::consume(const c::RingSlot& p,const m6::Lease& lease) {
    const auto h=p.draw.header;
    need(h.sequence==sequence_+1 && h.logical_frame_id==frame_,"capture Null packet order");
    auto use=[&](uint64_t id,c::BlockKind kind){
        need(id!=0,"capture Null missing root");
        BlockPtr b;
        if(auto frame=dynamic_cast<const Registry::Frame*>(&lease))b=frame->find(id);
        else if(auto owned=dynamic_cast<const Registry::Lease*>(&lease))b=owned->definitions.at(id);
        if(b && !b->replayable)unverified(b->unclassified);
        return lease.block(id,kind);
    };
    switch(h.kind) {
    case c::PacketKind::draw: {
        use(p.draw.state_id.value,c::BlockKind::state);
        auto s=m6::definition<c::StateBlock>(lease,p.draw.state_id.value,c::BlockKind::state);
        if(s.unclassified || !s.vertex_program.value || !s.pixel_program.value)unverified(p.draw.state_id.value);
        use(p.draw.bindings_id.value,c::BlockKind::binding);use(p.draw.constants_id.value,c::BlockKind::constant);
        use(p.draw.vertex_set_id.value,c::BlockKind::vertex_set);use(p.draw.target_set_id.value,c::BlockKind::target_set);
        if(p.draw.index_binding_id.value)use(p.draw.index_binding_id.value,c::BlockKind::index_binding);break;
    }
    case c::PacketKind::clear:use(p.clear.payload_id.value,c::BlockKind::clear_payload);use(p.clear.target_set_id.value,c::BlockKind::target_set);break;
    case c::PacketKind::resolve:if(!m6::definition<c::ResolveRecipe>(lease,p.resolve.recipe_id.value,c::BlockKind::resolve_recipe).verified)unverified();break;
    case c::PacketKind::end_frame:use(p.end_frame.frame_info_id.value,c::BlockKind::frame_info);use(p.end_frame.final_image.value,c::BlockKind::resource_version);++frame_;break;
    case c::PacketKind::upload:use(p.upload.recipe_id.value,c::BlockKind::upload_recipe);use(p.upload.bytes_id.value,c::BlockKind::byte_blob);break;
    case c::PacketKind::readback:throw std::runtime_error("synchronous Null cannot fabricate GPU readback bytes");
    case c::PacketKind::release:use(p.release.released_id,p.release.released_kind);break;
    default:throw std::runtime_error("capture Null unknown operation");
    }
    ++sequence_;
}
}
