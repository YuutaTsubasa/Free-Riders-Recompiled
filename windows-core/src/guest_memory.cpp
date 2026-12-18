#include "guest_memory.h"
#include "live/l4c.h"
#include <Windows.h>
#include <algorithm>
#include <cstring>
#include <stdexcept>

GuestMemory::GuestMemory() : versions_(std::make_unique<std::atomic<uint64_t>[]>(size / page_size)),
    protections_(std::make_unique<std::atomic<uint32_t>[]>(size / page_size)) {
    static std::atomic<uint64_t> identities{0};regions_identity_=++identities;
    base_ = static_cast<uint8_t*>(VirtualAlloc(nullptr, size + fast_guard_size, MEM_RESERVE | MEM_WRITE_WATCH, PAGE_READWRITE));
    if (!base_) throw std::runtime_error("cannot reserve flat guest address space");
    check_mapping_locked(0,size);
}
GuestMemory::~GuestMemory() {
    if (base_) VirtualFree(base_, 0, MEM_RELEASE);
}
void GuestMemory::validate(uint32_t address, uint64_t length) {
    if (length > size - address) throw std::out_of_range("guest range wraps address space");
}
void GuestMemory::commit(uint32_t address, uint64_t length) {
    std::lock_guard lock(heap_mutex_);
    commit_locked(address,length);
}
void GuestMemory::commit_locked(uint32_t address, uint64_t length) {
    validate(address, length);
    if (!length) return;
    const uint64_t start = uint64_t(address) & ~(uint64_t(page_size) - 1);
    const uint64_t end = (uint64_t(address) + length + page_size - 1) & ~(uint64_t(page_size) - 1);
    if (!VirtualAlloc(base_ + start, end - start, MEM_COMMIT, PAGE_READWRITE))
        throw std::runtime_error("cannot commit guest pages");
    for (uint64_t p=start/page_size;p<end/page_size;++p) {
        const auto logical=protections_[p].load(std::memory_order_relaxed)&~committed_bit;
        protections_[p].fetch_or(committed_bit | (logical ? 0 : 4),std::memory_order_release);
    }
    check_mapping_locked(address,length);
    mapping_generation_.fetch_add(1,std::memory_order_release);
}
void GuestMemory::set_protection(uint32_t address, uint64_t length, uint32_t protection) {
    std::lock_guard lock(heap_mutex_);
    set_protection_locked(address,length,protection);
}
void GuestMemory::set_protection_locked(uint32_t address, uint64_t length, uint32_t protection) {
    validate(address,length);
    if (protection!=2 && protection!=4 && protection!=0x204 && protection!=0x404)
        throw std::invalid_argument("unsupported logical guest protection");
    if (!length) return;
    const uint64_t end=(uint64_t(address)+length+page_size-1)/page_size;
    for (uint64_t p=address/page_size;p<end;++p) {
        auto entry=protections_[p].load(std::memory_order_relaxed);
        while (!protections_[p].compare_exchange_weak(entry,(entry&committed_bit)|protection,std::memory_order_release,
            std::memory_order_relaxed)) {}
    }
    check_mapping_locked(address,length);
}
uint32_t GuestMemory::protection(uint32_t address) const {
    return protections_[address/page_size].load(std::memory_order_acquire)&~committed_bit;
}
uint32_t GuestMemory::allocate_physical(uint32_t length, uint32_t alignment, uint32_t protection) {
    if (!length || !alignment || (alignment & (alignment - 1)) ||
        (protection!=4 && protection!=0x204 && protection!=0x404)) throw std::invalid_argument("invalid physical allocation");
    std::unique_lock copy_lock(physical_copy_mutex_,std::defer_lock);
    if(core::live::l4c_config().flags&core::live::l4c_region_cache)copy_lock.lock();
    std::lock_guard lock(heap_mutex_);
    alignment=std::max(alignment,page_size);
    // Recycle released pages, as upstream physical_memory.cpp does (GPL-3.0).
    uint64_t start=(0xE0000000ull+alignment-1)&~(uint64_t(alignment)-1);
    for (const auto& region:physical_regions_) {
        if (start+length<=region.address) break;
        start=(uint64_t(region.address)+region.size+alignment-1)&~(uint64_t(alignment)-1);
    }
    const uint64_t end = start + length;
    if (end > 0xFFD00000) throw std::bad_alloc();
    const auto rounded=(end + page_size - 1) & ~(uint64_t(page_size) - 1);
    const auto position=std::lower_bound(physical_regions_.begin(),physical_regions_.end(),start,
        [](const PhysicalRegion& region,uint64_t value) { return region.address<value; });
    if(physical_generation_==UINT64_MAX)throw std::runtime_error("physical allocation generation exhausted");
    regions_version_.fetch_add(1,std::memory_order_acq_rel);
    try {
        const auto inserted=physical_regions_.insert(position,{uint32_t(start),uint32_t(rounded-start),++physical_generation_});
        try {commit_locked(uint32_t(start),length);set_protection_locked(uint32_t(start),length,protection);}
        catch(...){physical_regions_.erase(inserted);throw;}
    }catch(...){regions_version_.fetch_add(1,std::memory_order_release);throw;}
    regions_version_.fetch_add(1,std::memory_order_release);
    return uint32_t(start);
}
// Exact-base free/query contract from upstream fcf9b77 physical_memory.cpp (GPL-3.0).
bool GuestMemory::free_physical(uint32_t address) {
    std::unique_lock copy_lock(physical_copy_mutex_,std::defer_lock);
    if(core::live::l4c_config().flags&core::live::l4c_region_cache)copy_lock.lock();
    std::lock_guard lock(heap_mutex_);
    const auto found=std::find_if(physical_regions_.begin(),physical_regions_.end(),
        [&](const PhysicalRegion& region) { return region.address==address; });
    if (found==physical_regions_.end()) return false;
    regions_version_.fetch_add(1,std::memory_order_acq_rel);
    try{decommit_locked(address,found->size,true);}catch(...){regions_version_.fetch_add(1,std::memory_order_release);throw;}
    physical_regions_.erase(found);
    regions_version_.fetch_add(1,std::memory_order_release);
    return true;
}
uint32_t GuestMemory::physical_allocation_size(uint32_t address) {
    std::lock_guard lock(heap_mutex_);
    const auto found=std::find_if(physical_regions_.begin(),physical_regions_.end(),
        [&](const PhysicalRegion& region) { return region.address==address; });
    return found==physical_regions_.end() ? 0 : found->size;
}
bool GuestMemory::owns_physical(uint32_t address, uint32_t length) {
    if (!length || uint64_t(address)+length>size) return false;
    if(core::live::l4c_config().flags&core::live::l4c_region_cache){PhysicalLifetime life;return try_physical_lifetime(address,length,life);}
    std::lock_guard lock(heap_mutex_);
    auto found=std::upper_bound(physical_regions_.begin(),physical_regions_.end(),address,
        [](uint32_t value,const PhysicalRegion& region) { return value<region.address; });
    if (found==physical_regions_.begin()) return false;
    --found;
    return address>=found->address && uint64_t(address)+length<=uint64_t(found->address)+found->size;
}
GuestMemory::PhysicalLifetime GuestMemory::physical_lifetime(uint32_t address, uint32_t length) {
    validate(address,length);
    PhysicalLifetime result{};
    if(try_physical_lifetime(address,length,result))return result;
    throw std::runtime_error("capture range has no physical allocation lifetime");
}
bool GuestMemory::try_physical_lifetime(uint32_t address,uint32_t length,PhysicalLifetime& result) {
    result={};if(uint64_t(address)+length>size)return false;
    struct Hit {uint64_t identity=0,version=0;PhysicalLifetime life{};};
    thread_local Hit hit;
    const bool cache=core::live::l4c_config().flags&core::live::l4c_region_cache;
    const auto version=regions_version_.load(std::memory_order_acquire);
    if(cache && length && !(version&1) && hit.identity==regions_identity_ && hit.version==version && address>=hit.life.address && uint64_t(address)+length<=uint64_t(hit.life.address)+hit.life.size) {
        result=hit.life;return true;
    }
    std::lock_guard lock(heap_mutex_);
    auto found=std::upper_bound(physical_regions_.begin(),physical_regions_.end(),address,
        [](uint32_t value,const PhysicalRegion& region){return value<region.address;});
    if(found!=physical_regions_.begin()) {
        const auto& r=*--found;
        if(address>=r.address && uint64_t(address)+length<=uint64_t(r.address)+r.size){result={r.address,r.size,r.generation};
            if(cache)hit={regions_identity_,regions_version_.load(std::memory_order_relaxed),result};return true;}
    }
    return false;
}
std::vector<std::byte> GuestMemory::snapshot_physical(uint32_t address,uint32_t length,uint64_t generation) {
    std::vector<std::byte> result;snapshot_physical(address,length,generation,result);return result;
}
void GuestMemory::snapshot_physical(uint32_t address,uint32_t length,uint64_t generation,std::vector<std::byte>& result) {
    validate(address,length);
    if(core::live::l4c_config().flags&core::live::l4c_region_cache){
        PhysicalLifetime life;if(!try_physical_lifetime(address,length,life) || life.generation!=generation)throw std::runtime_error("capture snapshot has stale/missing physical lifetime");
        result.resize(length);snapshot_physical(address,length,generation,result.data());return;
    }
    std::lock_guard lock(heap_mutex_);
    auto found=std::upper_bound(physical_regions_.begin(),physical_regions_.end(),address,
        [](uint32_t value,const PhysicalRegion& region){return value<region.address;});
    if(found!=physical_regions_.begin()) {
        const auto& r=*--found;
        if(address>=r.address && uint64_t(address)+length<=uint64_t(r.address)+r.size && r.generation==generation) {
            result.resize(length);read(address,result.data(),length);return;
        }
    }
    throw std::runtime_error("capture snapshot has stale/missing physical lifetime");
}
void GuestMemory::snapshot_physical(uint32_t address,uint32_t length,uint64_t generation,std::byte* dest) {
    validate(address,length);
    if(length && !dest)throw std::invalid_argument("null physical snapshot destination");
    const bool cache=core::live::l4c_config().flags&core::live::l4c_region_cache;
    std::shared_lock copy_lock(physical_copy_mutex_,std::defer_lock);if(cache)copy_lock.lock();
    std::unique_lock lock(heap_mutex_);
    auto found=std::upper_bound(physical_regions_.begin(),physical_regions_.end(),address,
        [](uint32_t value,const PhysicalRegion& region){return value<region.address;});
    if(found==physical_regions_.begin())throw std::runtime_error("capture snapshot has stale/missing physical lifetime");
    const auto& r=*--found;
    if(address<r.address || uint64_t(address)+length>uint64_t(r.address)+r.size || r.generation!=generation)
        throw std::runtime_error("capture snapshot has stale/missing physical lifetime");
    const auto version=regions_version_.load(std::memory_order_relaxed);
    if(cache)lock.unlock();
    read(address,dest,length);
    if(cache && regions_version_.load(std::memory_order_acquire)!=version)throw std::runtime_error("physical mapping changed during pinned snapshot");
}
void GuestMemory::write_physical(uint32_t address,uint64_t generation,std::span<const std::byte> bytes) {
    validate(address,bytes.size());
    const bool cache=core::live::l4c_config().flags&core::live::l4c_region_cache;
    std::shared_lock copy_lock(physical_copy_mutex_,std::defer_lock);if(cache)copy_lock.lock();
    std::unique_lock lock(heap_mutex_);
    auto found=std::upper_bound(physical_regions_.begin(),physical_regions_.end(),address,
        [](uint32_t value,const PhysicalRegion& region){return value<region.address;});
    if(found!=physical_regions_.begin()) {
        const auto& r=*--found;
        if(address>=r.address && uint64_t(address)+bytes.size()<=uint64_t(r.address)+r.size && generation==r.generation) {
            const auto version=regions_version_.load(std::memory_order_relaxed);if(cache)lock.unlock();
            write(address,bytes.data(),bytes.size());
            if(cache && regions_version_.load(std::memory_order_acquire)!=version)throw std::runtime_error("physical mapping changed during pinned write");return;
        }
    }
    throw std::runtime_error("GPU readback has no live physical allocation");
}
uint32_t GuestMemory::allocate_virtual(uint32_t length, bool large_pages, bool commit_pages) {
    if (!length) throw std::invalid_argument("empty virtual allocation");
    std::lock_guard lock(heap_mutex_);
    const uint64_t alignment=large_pages ? 65536 : page_size;
    const uint64_t rounded=(uint64_t(length)+alignment-1)&~(alignment-1);
    const uint64_t limit=large_pages ? 0x50000000 : 0x20000000;
    // First-fit reuse of released reservations, from upstream virtual_memory.cpp (GPL-3.0).
    uint64_t candidate=large_pages ? 0x40000000 : 0x10000000;
    for (const auto& region:virtual_regions_) {
        if (region.large!=large_pages) continue;
        if (candidate+rounded<=region.address) break;
        candidate=uint64_t(region.address)+region.size;
    }
    if (candidate+rounded>limit) throw std::bad_alloc();
    const auto address=uint32_t(candidate);
    const auto position=std::lower_bound(virtual_regions_.begin(),virtual_regions_.end(),address,
        [](const VirtualRegion& region,uint32_t value) { return region.address<value; });
    const auto inserted=virtual_regions_.insert(position,{address,uint32_t(rounded),large_pages});
    try { if (commit_pages) commit_locked(address,rounded); }
    catch (...) { virtual_regions_.erase(inserted); throw; }
    set_protection_locked(address,rounded,4);
    return address;
}
bool GuestMemory::commit_virtual(uint32_t address, uint32_t length) {
    if (!length) return false;
    std::lock_guard lock(heap_mutex_);
    for (const auto& region:virtual_regions_) {
        const uint64_t alignment=region.large ? 65536 : page_size;
        const uint64_t rounded=(uint64_t(length)+alignment-1)&~(alignment-1);
        if (address>=region.address && uint64_t(address)+rounded<=uint64_t(region.address)+region.size && address%alignment==0) {
            commit_locked(address,rounded); return true;
        }
    }
    return false;
}
bool GuestMemory::is_committed(uint32_t address, uint64_t length) const {
    if (length>size-address) return false;
    if (!length) return true;
    const uint64_t end=(uint64_t(address)+length+page_size-1)/page_size;
    for (uint64_t p=address/page_size;p<end;++p)
        if (!(protections_[p].load(std::memory_order_acquire)&committed_bit)) return false;
    return true;
}
uint64_t GuestMemory::reserved_virtual_bytes() {
    std::lock_guard lock(heap_mutex_);
    uint64_t result=0;
    for (const auto& region:virtual_regions_) result+=region.size;
    return result;
}
uint64_t GuestMemory::committed_bytes(uint32_t address, uint64_t length) const {
    validate(address,length);
    uint64_t total=0, cursor=address, end=cursor+length;
    while (cursor<end) {
        const uint64_t next=std::min(end,(cursor/page_size+1)*page_size);
        if (protections_[cursor/page_size].load(std::memory_order_acquire)&committed_bit) total+=next-cursor;
        cursor=next;
    }
    return total;
}
void GuestMemory::check_mapping_locked(uint32_t address, uint64_t length) const {
#ifdef CORE_MEMORY_SELF_CHECK
    // Only construction and mapping mutations call this, while no other mapping mutation can run.
    uint64_t cursor=address,end=cursor+length;
    while (cursor<end) {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(base_+cursor,&info,sizeof(info))) throw std::logic_error("guest memory self-check query failed");
        const uint64_t next=std::min(end,uint64_t(static_cast<uint8_t*>(info.BaseAddress)-base_)+info.RegionSize);
        for (uint64_t p=cursor/page_size;p<(next+page_size-1)/page_size;++p)
            if (bool(protections_[p].load(std::memory_order_acquire)&committed_bit)!=(info.State==MEM_COMMIT) ||
                (info.State==MEM_COMMIT && info.Protect!=PAGE_READWRITE))
                throw std::logic_error("guest commit table differs from OS backing");
        cursor=next;
    }
#endif
}
GuestMemory::WriteVersions GuestMemory::capture_write_versions(uint32_t address, uint64_t length) const {
    validate(address, length);
    WriteVersions result{address / page_size, {}};
    const uint64_t end = length ? (uint64_t(address) + length + page_size - 1) / page_size : result.first_page;
    for (uint64_t p = result.first_page; p < end; ++p) result.versions.push_back(versions_[p].load(std::memory_order_acquire));
    return result;
}
GuestMemory::WriteVersions GuestMemory::watch(uint32_t address, uint64_t length) { return capture_write_versions(address, length); }
bool GuestMemory::written_since(const WriteVersions& snapshot) const {
    if (snapshot.first_page > size / page_size || snapshot.versions.size() > size / page_size - snapshot.first_page)
        throw std::invalid_argument("invalid write snapshot");
    for (size_t i = 0; i < snapshot.versions.size(); ++i)
        if (versions_[snapshot.first_page + i].load(std::memory_order_acquire) != snapshot.versions[i]) return true;
    return false;
}
void GuestMemory::capture_track(uint32_t address,uint32_t length) {
    validate(address,length);if(!length)return;
    const uint32_t first=address/page_size,end=uint32_t((uint64_t(address)+length+page_size-1)/page_size);
    auto it=std::lower_bound(capture_ranges_.begin(),capture_ranges_.end(),first,[](const auto& range,uint32_t page){return range.second<page;});
    if(it!=capture_ranges_.end() && it->first<=first && it->second>=end)return;
    auto last=it;uint32_t begin=first,limit=end;
    while(last!=capture_ranges_.end() && last->first<=limit){begin=std::min(begin,last->first);limit=std::max(limit,last->second);++last;}
    it=capture_ranges_.erase(it,last);capture_ranges_.insert(it,{begin,limit});
    // A batched reset may already have seen writes in a gap that is only now consumed.
    if(!capture_untracked_.empty())for(auto page=first;page<end;++page)if(capture_untracked_[page]) {
        capture_promoted_pages_.push_back(page);
        capture_untracked_[page]=0;
        if(!capture_frame_seen_[page]){capture_frame_seen_[page]=1;capture_frame_pages_.push_back(page);}
    }
}
void GuestMemory::capture_ranges(std::span<const std::pair<uint32_t,uint32_t>> ranges) {
    capture_ranges_.clear();for(auto [address,length]:ranges)capture_track(address,length);
}
void GuestMemory::capture_poll(uint32_t address,uint32_t length) {
    validate(address,length);
    if(capture_epoch_==UINT64_MAX)throw std::runtime_error("guest capture frame epoch exhausted");
    if(capture_pages_.empty())capture_pages_.resize(size/page_size);
    if(capture_groups_.empty())capture_groups_.resize(size/page_size/64);
    if(capture_frame_seen_.empty())capture_frame_seen_.resize(size/page_size);
    if(capture_untracked_.empty())capture_untracked_.resize(size/page_size);
    ++capture_epoch_;
    // Publish promoted gap writes after the new observer's baseline, even if write-watch was reset.
    for(auto page:capture_promoted_pages_)capture_pages_[page]=capture_groups_[page/64]=capture_epoch_;
    capture_promoted_pages_.clear();
    if(!length && capture_ranges_.empty())return;
    // The flat guest space is one MEM_WRITE_WATCH reservation, including its uncommitted gaps.
    const std::pair<uint32_t,uint32_t> range=length?
        std::pair{address/page_size,uint32_t((uint64_t(address)+length+page_size-1)/page_size)}:
        std::pair{capture_ranges_.front().first,capture_ranges_.back().second};
    const auto ranges=std::span(&range,1);
    for(auto [first,end]:ranges) {
        if(write_watch_scratch_.size()<end-first)write_watch_scratch_.resize(end-first);
        ULONG_PTR count=end-first;ULONG granularity=0;++capture_watch_queries_;
        capture_writer_queries_+=length!=0;
        capture_watch_pages_+=end-first;
        if(GetWriteWatch(WRITE_WATCH_FLAG_RESET,base_+uint64_t(first)*page_size,SIZE_T(end-first)*page_size,write_watch_scratch_.data(),&count,&granularity)!=0 || granularity!=page_size)
            throw std::runtime_error("guest write watch query failed");
        for(ULONG_PTR i=0;i<count;++i) {
            const auto page=uint32_t((static_cast<uint8_t*>(write_watch_scratch_[i])-base_)/page_size);
            if(page<first || page>=end)throw std::runtime_error("guest write watch page outside tracked range");
            capture_pages_[page]=capture_epoch_;capture_groups_[page/64]=capture_epoch_;
            if(!length) {
                const auto at=std::upper_bound(capture_ranges_.begin(),capture_ranges_.end(),page,[](uint32_t p,auto r){return p<r.first;});
                if(at==capture_ranges_.begin() || std::prev(at)->second<=page){capture_untracked_[page]=1;continue;}
            }
            if(!capture_frame_seen_[page]){capture_frame_seen_[page]=1;capture_frame_pages_.push_back(page);}
        }
    }
}
uint64_t GuestMemory::capture_end_frame() {
    capture_poll();const auto count=capture_frame_pages_.size();
    for(auto page:capture_frame_pages_)capture_frame_seen_[page]=0;
    if(core::live::l4c_config().check)capture_last_pages_=capture_frame_pages_;
    capture_frame_pages_.clear();return count;
}
bool GuestMemory::capture_changed(CaptureStamp& stamp,uint32_t address,uint32_t length,bool pages,bool track) {
    validate(address,length);stamp.changed_pages.clear();
    const uint64_t first=address/page_size,end=length?(uint64_t(address)+length+page_size-1)/page_size:first;
    // Frame/writer segment polls publish page epochs; stamp checks only read this table.
    const auto mapping=mapping_generation();
    bool changed=stamp.address!=address || stamp.length!=length || stamp.pages!=pages || stamp.versions.size()!=1;
    if(changed && track)capture_track(address,length);
    if(!changed && stamp.epoch==capture_epoch_ && stamp.versions.back()==mapping)return false;
    const bool all=changed || stamp.versions.back()!=mapping;
    if(capture_pages_.empty())capture_pages_.resize(size/page_size);
    if(capture_groups_.empty())capture_groups_.resize(size/page_size/64);
    const auto previous=stamp.epoch;
    stamp.address=address;stamp.length=length;stamp.pages=pages;stamp.versions.resize(1);
    changed|=stamp.versions.back()!=mapping;stamp.versions.back()=mapping;
    stamp.epoch=capture_epoch_;
    for(uint64_t group=first/64;group<(end+63)/64;++group) {
        if(!all && capture_groups_[group]<=previous)continue;
        for(uint64_t page=std::max(first,group*64);page<std::min(end,(group+1)*64);++page)
            if(all || capture_pages_[page]>previous){stamp.changed_pages.push_back(uint32_t(page));changed=true;}
    }
    return changed;
}
void GuestMemory::modified(uint32_t address, uint64_t length) {
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    const uint64_t end = (uint64_t(address) + length + page_size - 1) / page_size;
    for (uint64_t p = address / page_size; p < end; ++p) versions_[p].fetch_add(1, std::memory_order_release);
#endif
}
void GuestMemory::write(uint32_t address, const void* data, uint64_t length) {
    validate(address, length);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_RAW || CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
    if (length) std::memcpy(base_+address,data,length);
#else
    auto* input = static_cast<const uint8_t*>(data);
    while (length) {
        const uint64_t count = std::min<uint64_t>(length, ReservationTable::granule - address % ReservationTable::granule);
        auto& stripe = reservations_.stripe(address);
        std::lock_guard lock(stripe.mutex);
        std::memcpy(base_ + address, input, count);
        ++stripe.version;
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
        modified(address, count);
#endif
        input += count; length -= count; address += uint32_t(count);
    }
#endif
}
void GuestMemory::read(uint32_t address, void* data, uint64_t length) {
    validate(address, length);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_RAW || CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
    if (length) std::memcpy(data,base_+address,length);
#else
    auto* output = static_cast<uint8_t*>(data);
    while (length) {
        const uint64_t count = std::min<uint64_t>(length, ReservationTable::granule - address % ReservationTable::granule);
        auto& stripe = reservations_.stripe(address);
        std::lock_guard lock(stripe.mutex);
        std::memcpy(output, base_ + address, count);
        output += count; length -= count; address += uint32_t(count);
    }
#endif
}
// Observable MEM_DECOMMIT behavior from upstream virtual_memory.cpp (GPL-3.0).
uint32_t GuestMemory::virtual_region_size(uint32_t address) {
    std::lock_guard lock(heap_mutex_);
    const auto found=std::find_if(virtual_regions_.begin(),virtual_regions_.end(),
        [&](const VirtualRegion& region) { return region.address==address; });
    return found==virtual_regions_.end() ? 0 : found->size;
}
bool GuestMemory::decommit_virtual(uint32_t address, uint32_t length, bool release) {
    if (!length) return false;
    std::lock_guard heap_lock(heap_mutex_);
    const auto found=std::find_if(virtual_regions_.begin(),virtual_regions_.end(),[&](const VirtualRegion& region) {
        const uint32_t alignment=region.large ? 65536 : page_size;
        return (!release || (address==region.address && length==region.size)) &&
            address>=region.address && uint64_t(address)+length<=uint64_t(region.address)+region.size &&
            address%alignment==0 && length%alignment==0;
    });
    if (found==virtual_regions_.end()) return false;
    decommit_locked(address,length,release);
    if (release) virtual_regions_.erase(found);
    return true;
}
void GuestMemory::decommit_locked(uint32_t address, uint32_t length, bool release) {
    for (const auto& weak:pending_writes_) if (const auto pin=weak.lock())
        for (const auto range:{std::pair{pin->address,pin->length},std::pair{pin->io,pin->io ? 8u : 0u}})
            if (range.second && uint64_t(address)<uint64_t(range.first)+range.second &&
                uint64_t(range.first)<uint64_t(address)+length)
                throw std::runtime_error("guest free overlaps pending file IO");
#if CORE_MEMORY_BACKEND != CORE_MEMORY_BACKEND_RAW
    std::array<std::unique_lock<ReservationTable::Mutex>,ReservationTable::stripe_count> locks;
    std::array<bool,ReservationTable::stripe_count> touched{};
    const uint64_t first=address/ReservationTable::granule;
    const uint64_t end=(uint64_t(address)+length)/ReservationTable::granule;
    for (uint64_t i=first;i<std::min(end,first+ReservationTable::stripe_count);++i) touched[i%ReservationTable::stripe_count]=true;
    for (unsigned i=0;i<locks.size();++i) if (touched[i]) {
        auto& stripe=reservations_.stripe(i*ReservationTable::granule);
        locks[i]=std::unique_lock(stripe.mutex);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
        stripe.version=stripe.next_version();
#else
        ++stripe.version;
#endif
    }
#endif
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
    modified(address,length);
#endif
    if (!VirtualFree(base_+address,length,MEM_DECOMMIT)) throw std::runtime_error("guest decommit failed");
    unmap_generation_.fetch_add(1,std::memory_order_release);
    mapping_generation_.fetch_add(1,std::memory_order_release);
    for (uint64_t p=address/page_size;p<(uint64_t(address)+length)/page_size;++p)
        protections_[p].fetch_and(release ? 0u : ~committed_bit,std::memory_order_release);
    check_mapping_locked(address,length);
}
std::shared_ptr<const GuestMemory::PendingWrite> GuestMemory::pin_file_outputs(uint32_t address, uint32_t length, uint32_t io) {
    std::lock_guard lock(heap_mutex_);
    if ((io && !is_committed(io,8)) || (length && !is_committed(address,length)))
        throw std::runtime_error("invalid pending file outputs");
    auto pin=std::make_shared<const PendingWrite>(PendingWrite{address,length,io});
    std::erase_if(pending_writes_,[](const auto& weak) { return weak.expired(); });
    pending_writes_.push_back(pin);
    return pin;
}
static void validate_reservation(uint32_t address, unsigned width) {
    if ((width != 4 && width != 8) || address % width) throw std::invalid_argument("unaligned reservation");
    GuestMemory::validate(address, width);
}
uint64_t GuestMemory::load_reserved(uint32_t address, unsigned width, ReservationTable::Token& token) {
    validate_reservation(address, width);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
    auto& stripe=reservations_.stripe(address);
    std::lock_guard lock(stripe.mutex);
#endif
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_RAW || CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
    if (width==4) {
        const auto raw=std::atomic_ref(*reinterpret_cast<uint32_t*>(base_+address)).load(std::memory_order_acquire);
        token={address,raw,width,true};
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
        token.version=stripe.version;
#endif
        return swap_scalar(raw);
    }
    const auto raw=std::atomic_ref(*reinterpret_cast<uint64_t*>(base_+address)).load(std::memory_order_acquire);
    token={address,raw,width,true};
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
    token.version=stripe.version;
#endif
    return swap_scalar(raw);
#else
    auto& stripe = reservations_.stripe(address);
    std::lock_guard lock(stripe.mutex);
    uint64_t result = 0;
    for (unsigned i = 0; i < width; ++i) result = (result << 8) | base_[uint64_t(address) + i];
    token = {address, stripe.version, width, true};
    return result;
#endif
}
bool GuestMemory::store_conditional(uint32_t address, uint64_t value, unsigned width, ReservationTable::Token& token) {
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_RAW || CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
    const auto reserved=token;
    token.valid=false;
    validate_reservation(address,width);
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
    auto& stripe=reservations_.stripe(address);
    std::lock_guard lock(stripe.mutex);
#endif
    if (!reserved.valid || reserved.address!=address || reserved.width!=width) return false;
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
    if (reserved.version!=stripe.version) return false;
    const auto next_version=stripe.next_version();
#endif
    bool success;
    if (width==4) {
        auto expected=uint32_t(reserved.value);
        success=std::atomic_ref(*reinterpret_cast<uint32_t*>(base_+address)).compare_exchange_strong(
            expected,swap_scalar(uint32_t(value)),std::memory_order_acq_rel,std::memory_order_acquire);
    } else {
        auto expected=reserved.value;
        success=std::atomic_ref(*reinterpret_cast<uint64_t*>(base_+address)).compare_exchange_strong(
            expected,swap_scalar(value),std::memory_order_acq_rel,std::memory_order_acquire);
    }
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
    if (success) stripe.version=next_version;
#endif
    return success;
#else
    validate_reservation(address, width);
    auto& stripe = reservations_.stripe(address);
    std::lock_guard lock(stripe.mutex);
    bool success = token.valid && token.address == address && token.width == width && token.version == stripe.version;
    token.valid = false;
    if (success) {
        for (unsigned i = 0; i < width; ++i) base_[uint64_t(address) + i] = uint8_t(value >> ((width - 1 - i) * 8));
        ++stripe.version;
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_MUTEX
        modified(address, width);
#endif
    }
    return success;
#endif
}
