#pragma once
#include <array>
#include <cstdint>
#include <mutex>
#include <stdexcept>

#define CORE_MEMORY_BACKEND_MUTEX 0
#define CORE_MEMORY_BACKEND_INLINE_MUTEX 1
#define CORE_MEMORY_BACKEND_FLAG 2
#define CORE_MEMORY_BACKEND_RAW 3
#define CORE_MEMORY_BACKEND_VERSIONED 4
#ifndef CORE_MEMORY_BACKEND
#define CORE_MEMORY_BACKEND CORE_MEMORY_BACKEND_VERSIONED
#endif

#include <atomic>
#include <immintrin.h>

class ReservationLock {
public:
    __forceinline void lock() {
        uint32_t expected=0;
        if (state_.compare_exchange_strong(expected,1,std::memory_order_acquire,std::memory_order_relaxed)) return;
        lock_contended();
    }
    __forceinline void unlock() {
        if (state_.exchange(0,std::memory_order_release)==2) state_.notify_one();
    }
private:
    void lock_contended();
    // 0 free, 1 held, 2 held with waiters; contended acquisition keeps the wake obligation.
    std::atomic<uint32_t> state_{0};
};

class ReservationTable {
public:
    static constexpr uint32_t granule = 128;
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
    static constexpr size_t stripe_count = 1024;
#else
    static constexpr size_t stripe_count = 4096;
#endif
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_FLAG || CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
    using Mutex = ReservationLock;
    struct alignas(64) Stripe {
        Mutex mutex;
        uint64_t version = 0;
        uint64_t next_version() const {
            if (version == UINT64_MAX) throw std::overflow_error("reservation count exhausted");
            return version + 1;
        }
    };
    static_assert(sizeof(Stripe)==64);
#else
    using Mutex = std::mutex;
    struct Stripe { Mutex mutex; uint64_t version = 0; };
#endif
    struct Token {
        uint32_t address = 0;
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_RAW || CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
        uint64_t value = 0;
#else
        uint64_t version = 0;
#endif
        unsigned width = 0;
        bool valid = false;
#if CORE_MEMORY_BACKEND == CORE_MEMORY_BACKEND_VERSIONED
        uint64_t version = 0;
#endif
    };
    Stripe& stripe(uint32_t address) { return stripes_[(address / granule) % stripes_.size()]; }
private:
    std::array<Stripe, stripe_count> stripes_;
};
