#pragma once
// A short spin before a lock or a handoff puts the thread to sleep (Issue #515).
//
// Guest threads hand each other locks many times a frame: the title's critical
// sections (guest_critical_sections.cpp), the pool allocator's lock
// (nui_hooks.cpp). Each wait that sleeps costs a context switch here and a
// wakeup there; a phone with two big cores and six little ones (an Oppo A6 5G)
// wakes a sleeping thread late, while the holder, often on another core, lets
// go within microseconds. So the waiter first watches for a few microseconds,
// as the console's own critical sections spin before they wait.
//
// SFR_LOCK_SPIN_US: how long (microseconds, default 20; 0 = sleep at once, as
// before). The wait is the same either way; only how soon it notices changes.
#include <chrono>
#include <cstdlib>
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <immintrin.h>
#endif

namespace sfr {
inline void cpu_relax() noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
#if defined(_MSC_VER) && !defined(__clang__)
    __yield();
#else
    asm volatile("yield");
#endif
#elif defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
    _mm_pause();
#endif
}
inline std::chrono::nanoseconds lock_spin_limit() {
    static const std::chrono::nanoseconds limit = [] {
        const char* text = std::getenv("SFR_LOCK_SPIN_US");
        const long value = text && *text ? std::strtol(text, nullptr, 10) : 20;
        return std::chrono::microseconds(value >= 0 && value <= 10000 ? value : 20);
    }();
    return limit;
}
// Whether ready() became true within the spin limit (it is asked once more at
// the end, so a zero limit asks once).
template <class Ready>
bool spin_until(Ready&& ready) {
    const auto limit = lock_spin_limit();
    if (limit.count() == 0) return ready();
    const auto until = std::chrono::steady_clock::now() + limit;
    for (;;) {
        for (int i = 0; i < 32; ++i) {
            if (ready()) return true;
            cpu_relax();
        }
        if (std::chrono::steady_clock::now() >= until) return ready();
    }
}
// lock(), after trying for the spin limit.
template <class Mutex>
void lock_spinning(Mutex& mutex) {
    if (!spin_until([&] { return mutex.try_lock(); })) mutex.lock();
}
// std::lock_guard's job, with lock_spinning.
template <class Mutex>
class SpinningLock {
public:
    explicit SpinningLock(Mutex& mutex) : mutex_(mutex) { lock_spinning(mutex_); }
    ~SpinningLock() { mutex_.unlock(); }
    SpinningLock(const SpinningLock&) = delete;
    SpinningLock& operator=(const SpinningLock&) = delete;
private:
    Mutex& mutex_;
};
}
