// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../m6/executor.h"
#include "../gfx/contract/trace.h"
#include <map>
#include <set>
#include <algorithm>
#include <memory_resource>
#include <unordered_map>

namespace core::capture {
namespace c = gfx::contract;
struct Block;
struct BlockRef {
    const Block* value=nullptr;
    const Block* operator->() const { return value; }
    const Block* get() const { return value; }
    explicit operator bool() const { return value!=nullptr; }
    void reset() { value=nullptr; }
    bool operator==(const BlockRef&) const = default;
};
static_assert(std::is_trivially_copyable_v<BlockRef>);
using BlockPtr=BlockRef;
struct Block {
    std::span<const std::byte> bytes;
    std::span<const BlockPtr> dependencies;
    struct Span { uint32_t offset, source, length; BlockPtr block; };
    std::span<const Span> spans;
    bool replayable=true,persistent=false,queued=false;
    uint64_t charge=0,marked=0,unclassified=0,references=1,defined=0;
    Block* garbage_next=nullptr;
    c::BlockHeader header() const { c::BlockHeader h; if(bytes.size()<sizeof(h))throw std::runtime_error("short owned BlockHeader");std::memcpy(&h,bytes.data(),sizeof(h));return h; }
};
class Registry {
public:
    explicit Registry(uint64_t budget = 128ull << 20);
    ~Registry();
    Registry(Registry&&) noexcept;
    Registry& operator=(Registry&&) noexcept;
    BlockPtr add(c::BlockKind, std::span<const std::byte> fixed, std::span<const std::byte> tail = {}, std::span<const BlockPtr> deps = {});
    template<class T> BlockPtr add(c::BlockKind kind, T value, std::span<const BlockPtr> deps = {}) {
        return add(kind,std::as_bytes(std::span(&value,1)),{},deps);
    }
    template<class T> BlockPtr add(c::BlockKind kind,T value,std::initializer_list<BlockPtr> deps) { return add(kind,value,std::span<const BlockPtr>(deps.begin(),deps.size())); }
    template<class T, class E> BlockPtr section(c::BlockKind kind, T value, c::Section T::* field, std::span<const E> entries, std::span<const BlockPtr> deps = {}) {
        if (!entries.empty()) value.*field = {uint32_t(sizeof(T)),uint32_t(entries.size()),sizeof(E),uint32_t(entries.size_bytes())};
        return add(kind,std::as_bytes(std::span(&value,1)),std::as_bytes(entries),deps);
    }
    template<class T,class E> BlockPtr section(c::BlockKind kind,T value,c::Section T::* field,std::span<const E> entries,std::initializer_list<BlockPtr> deps) { return section(kind,value,field,entries,std::span<const BlockPtr>(deps.begin(),deps.size())); }
    BlockPtr blob(std::span<const std::byte>);
    bool matches(BlockPtr,uint32_t offset,std::span<const std::byte>) const;
    BlockPtr patch(BlockPtr prior, uint32_t length, uint32_t offset, std::span<const std::byte>);
    m6::LeasePtr lease(std::span<const BlockPtr> roots);
    const m6::Lease& synchronous_lease(std::span<const BlockPtr> roots);
    void retire_lease();
    void end_frame(std::span<const BlockPtr> persistent_roots);
    void collect(std::span<const BlockPtr> roots);
    bool contains(uint64_t id) const;
    BlockPtr find(uint64_t id) const;
    uint64_t created_blocks() const { return next_; }
    static uint64_t id(const BlockPtr& b) { return b ? b->header().id : 0; }
    // The generation comes from the memory owner, never from a pointer/hash.
    struct Resource {
        uint64_t generation;
        uint32_t address, length, writers = 0;
        BlockPtr allocation, resource, version, cpu_observation;
        bool initialized = false;
        uint64_t observed_frame=0, mapping_generation=0, gpu_sequence=0;
        std::vector<std::pair<uint32_t,uint32_t>> initialized_ranges;
    };
    Resource create(uint32_t address, uint32_t length, uint64_t generation, c::ResourceKind, c::StorageKind = c::StorageKind::guest_view, BlockPtr backing = {}, uint64_t backing_offset=0);
#if CORE_CAPTURE_MODE >= 2
    uint64_t copy_bytes=0,copy_count=0,largest_copy=0;
    uint64_t definitions_imported=0,blocks_reclaimed=0;
    double largest_copy_ms=0;
#endif
    void begin(Resource&, uint64_t generation);
    void complete(Resource&, uint64_t generation, uint32_t offset, std::span<const std::byte> bytes, uint32_t pc=0, uint32_t lr=0, bool complete_content=true);
    BlockPtr gpu(Resource&, uint64_t sequence, c::ContentOrigin);
    void share(Resource&, const Resource&);
    void invalidate(Resource&);
    void check(const Resource&, uint64_t generation, uint32_t offset, uint32_t length) const;
    uint64_t live_bytes() const;
    uint64_t live_block_bytes() const;
    uint64_t live_blob_bytes() const;
    uint64_t live_blocks() const;
    bool collection_due() const;
private:
    friend class Null;
    struct Storage;
    struct Lease;
    struct Frame;
    uint64_t next_=0,batch_=0,budget_,collection_limit_;
    std::shared_ptr<Storage> storage_;
    struct Retained { std::weak_ptr<const Lease> lease; std::vector<BlockPtr> roots; };
    std::vector<Retained> leases_;
    std::vector<BlockPtr> roots_,next_roots_;
    std::vector<Block::Span> patch_scratch_;
    std::unique_ptr<Frame> frame_;
    BlockPtr store(c::BlockKind, std::span<const std::byte>, std::span<const std::byte>, std::span<const BlockPtr>, std::span<const Block::Span>);
};
// Contiguous wire materialization belongs to the requesting lease/diagnostic writer.
std::vector<std::byte> materialize(const BlockPtr&);
std::span<const std::byte> blob(const BlockPtr&); // Contiguous blobs only.
// Synchronous consumption owns the same lease D will receive. No guest access.
class Null {
public:
    void consume(const c::RingSlot&, const m6::Lease&);
    bool replayable() const { return replayable_; }
    void resume(uint64_t sequence, uint64_t frame) { sequence_=sequence;frame_=frame; }
    void unverified(uint64_t resource=0) {
        replayable_ = false;
#if CORE_CAPTURE_MODE >= 2
        auto at=std::lower_bound(unclassified_.begin(),unclassified_.end(),resource);
        if(at==unclassified_.end() || *at!=resource)unclassified_.insert(at,resource);
#endif
    }
#if CORE_CAPTURE_MODE >= 2
    uint64_t take_unclassified() { auto size=unclassified_.size();unclassified_.clear();return size; }
#endif
private:
    uint64_t sequence_ = 0, frame_ = 1;
#if CORE_CAPTURE_MODE >= 2
    std::vector<uint64_t> unclassified_;
#endif
    bool replayable_ = true;
};
}
