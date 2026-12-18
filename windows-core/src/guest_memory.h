#pragma once
#include "reservation.h"
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <shared_mutex>
#include <vector>
#include <cstring>
#include <stdexcept>
#include <type_traits>

#ifndef CORE_FAST_MEMORY
#define CORE_FAST_MEMORY 0
#endif
// CORE_FAST_MEMORY only changes the raw and versioned backends; the others keep their locks.
#if CORE_FAST_MEMORY && (CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_RAW || CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED)
#define CORE_FAST_GUEST_MEMORY 1
#else
#define CORE_FAST_GUEST_MEMORY 0
#endif

class GuestMemory {
public:
    static constexpr uint64_t size = 1ull << 32;
    // Reserved, never committed bytes after the 4 GiB guest space: unchecked fast scalar accesses
    // can run at most 7 bytes past 0xFFFFFFFF, and must fault there instead of reaching host memory.
    static constexpr uint64_t fast_guard_size = CORE_FAST_GUEST_MEMORY ? 65536 : 0;
    static constexpr uint32_t page_size = 4096;
    struct WriteVersions { uint32_t first_page; std::vector<uint64_t> versions; };
    GuestMemory();
    ~GuestMemory();
    GuestMemory(const GuestMemory&) = delete;
    GuestMemory& operator=(const GuestMemory&) = delete;
    uint8_t* base() const { return base_; }
    void commit(uint32_t address, uint64_t length);
    uint32_t allocate_physical(uint32_t length, uint32_t alignment = page_size, uint32_t protection = 4);
    bool free_physical(uint32_t address);
    uint32_t physical_allocation_size(uint32_t address);
    struct PhysicalLifetime { uint32_t address, size; uint64_t generation; };
    bool try_physical_lifetime(uint32_t address, uint32_t length, PhysicalLifetime&);
    uint64_t mapping_generation() const { return mapping_generation_.load(std::memory_order_acquire); }
    // Changes only when pages leave the mapping. Read after mapping_generation(): it moves first.
    uint64_t unmap_generation() const { return unmap_generation_.load(std::memory_order_acquire); }
    PhysicalLifetime physical_lifetime(uint32_t address, uint32_t length);
    std::vector<std::byte> snapshot_physical(uint32_t address, uint32_t length, uint64_t generation);
    void snapshot_physical(uint32_t address,uint32_t length,uint64_t generation,std::vector<std::byte>&);
    void snapshot_physical(uint32_t address,uint32_t length,uint64_t generation,std::byte* dest);
    void write_physical(uint32_t address,uint64_t generation,std::span<const std::byte>);
    void set_protection(uint32_t address, uint64_t length, uint32_t protection);
    uint32_t protection(uint32_t address) const;
    bool owns_physical(uint32_t address, uint32_t length);
    uint32_t allocate_virtual(uint32_t length, bool large_pages, bool commit_pages = true);
    bool commit_virtual(uint32_t address, uint32_t length);
    uint32_t virtual_region_size(uint32_t address);
    bool decommit_virtual(uint32_t address, uint32_t length, bool release = false);
    struct PendingWrite { uint32_t address, length, io; };
    std::shared_ptr<const PendingWrite> pin_file_outputs(uint32_t address, uint32_t length, uint32_t io);
    // Queries do not pin mappings or provide a range snapshot; callers retain object lifetime/file pins.
    bool is_committed(uint32_t address, uint64_t length) const;
    uint64_t reserved_virtual_bytes();
    uint64_t committed_bytes(uint32_t address, uint64_t length) const;
    WriteVersions watch(uint32_t address, uint64_t length);
    WriteVersions capture_write_versions(uint32_t address, uint64_t length) const;
    bool written_since(const WriteVersions& snapshot) const;
    struct CaptureStamp { uint32_t address=0, length=0; bool pages=false; uint64_t epoch=UINT64_MAX; std::vector<uint64_t> versions; std::vector<uint32_t> changed_pages; };
    bool capture_changed(CaptureStamp&, uint32_t address, uint32_t length, bool pages=false,bool track=true);
    void capture_track(uint32_t address,uint32_t length);
    void capture_poll(uint32_t address=0,uint32_t length=0);
    uint64_t capture_end_frame();
    std::span<const uint32_t> capture_dirty_pages() const {return capture_last_pages_;}
    void capture_ranges(std::span<const std::pair<uint32_t,uint32_t>>);
    uint64_t capture_watch_queries() const { return capture_watch_queries_; }
    uint64_t capture_watch_pages() const { return capture_watch_pages_; }
    uint64_t capture_writer_queries() const { return capture_writer_queries_; }
    void write(uint32_t address, const void* data, uint64_t length);
    void read(uint32_t address, void* data, uint64_t length);
#if CORE_MEMORY_BACKEND != CORE_MEMORY_BACKEND_MUTEX
    template<class T> __forceinline T load_scalar(uint32_t address) {
        static_assert(std::is_unsigned_v<T> && (sizeof(T)==1 || sizeof(T)==2 || sizeof(T)==4 || sizeof(T)==8));
        if (uint64_t(address)>size-sizeof(T)) throw std::out_of_range("guest range wraps address space");
        T value;
        if (address%ReservationTable::granule>ReservationTable::granule-sizeof(T)) {
            read(address,&value,sizeof(value));
        } else {
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_RAW || CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
            if (address%sizeof(T)==0) value=*reinterpret_cast<const volatile T*>(base_+address);
            else std::memcpy(&value,base_+address,sizeof(value));
#else
            auto& stripe=reservations_.stripe(address);
            std::lock_guard lock(stripe.mutex);
            std::memcpy(&value,base_+address,sizeof(value));
#endif
        }
        return swap_scalar(value);
    }
    template<class T> __forceinline void store_scalar(uint32_t address, T value) {
        static_assert(std::is_unsigned_v<T> && (sizeof(T)==1 || sizeof(T)==2 || sizeof(T)==4 || sizeof(T)==8));
        if (uint64_t(address)>size-sizeof(T)) throw std::out_of_range("guest range wraps address space");
        value=swap_scalar(value);
        if (address%ReservationTable::granule>ReservationTable::granule-sizeof(T)) {
            write(address,&value,sizeof(value));
        } else {
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_RAW || CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
            // shortcut: raw paths mix plain and atomic_ref access; use a defined memory model before production.
            if (address%sizeof(T)==0) *reinterpret_cast<volatile T*>(base_+address)=value;
            else std::memcpy(base_+address,&value,sizeof(value));
#else
            auto& stripe=reservations_.stripe(address);
            std::lock_guard lock(stripe.mutex);
            std::memcpy(base_+address,&value,sizeof(value));
            ++stripe.version;
#endif
        }
    }
#endif
    uint64_t load_reserved(uint32_t address, unsigned width, ReservationTable::Token& token);
    bool store_conditional(uint32_t address, uint64_t value, unsigned width, ReservationTable::Token& token);
    static void validate(uint32_t address, uint64_t length);
private:
    template<class T> static T swap_scalar(T value) {
        if constexpr (sizeof(T)==1) return value;
        else if constexpr (sizeof(T)==2) return __builtin_bswap16(value);
        else if constexpr (sizeof(T)==4) return __builtin_bswap32(value);
        else return __builtin_bswap64(value);
    }
    static constexpr uint32_t committed_bit = 0x80000000;
    void commit_locked(uint32_t address, uint64_t length);
    void set_protection_locked(uint32_t address, uint64_t length, uint32_t protection);
    void decommit_locked(uint32_t address, uint32_t length, bool release);
    void check_mapping_locked(uint32_t address, uint64_t length) const;
    void modified(uint32_t address, uint64_t length);
    uint8_t* base_ = nullptr;
    // Keep page-version storage/API for reference tests; only mutex updates it in this experiment.
    std::unique_ptr<std::atomic<uint64_t>[]> versions_;
    std::unique_ptr<std::atomic<uint32_t>[]> protections_;
    std::vector<uint64_t> capture_pages_;
    std::vector<void*> write_watch_scratch_;
    // shortcut: prior consumed bounds remain tracked; prune freed spans if sparse reservation traversal dominates.
    std::vector<std::pair<uint32_t,uint32_t>> capture_ranges_;
    std::vector<uint64_t> capture_groups_;
    std::vector<uint8_t> capture_frame_seen_;
    std::vector<uint8_t> capture_untracked_;
    std::vector<uint32_t> capture_frame_pages_;
    std::vector<uint32_t> capture_last_pages_;
    std::vector<uint32_t> capture_promoted_pages_;
    uint64_t capture_epoch_=0,capture_watch_queries_=0,capture_watch_pages_=0,capture_writer_queries_=0;
#if CORE_MEMORY_BACKEND != CORE_MEMORY_BACKEND_RAW
    ReservationTable reservations_;
#endif
    ReservationLock heap_mutex_;
    // A version recheck cannot undo a copy through decommitted/reused pages.
    std::shared_mutex physical_copy_mutex_;
    struct VirtualRegion { uint32_t address, size; bool large; };
    std::vector<VirtualRegion> virtual_regions_;
    struct PhysicalRegion { uint32_t address, size; uint64_t generation; };
    uint64_t physical_generation_ = 0;
    std::atomic<uint64_t> mapping_generation_{0};
    std::atomic<uint64_t> unmap_generation_{0};
    std::atomic<uint64_t> regions_version_{0};
    uint64_t regions_identity_;
    std::vector<PhysicalRegion> physical_regions_;
    std::vector<std::weak_ptr<const PendingWrite>> pending_writes_;
};
