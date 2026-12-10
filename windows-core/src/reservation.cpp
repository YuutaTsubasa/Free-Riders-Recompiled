#include "reservation.h"
// The table is owned by each address space; tokens belong to individual threads.
void ReservationLock::lock_contended() {
    // Keep spinning/waiting out of the inlined, uncontended scalar path.
    for (unsigned i=0;i<64;++i) {
        _mm_pause();
        uint32_t expected=0;
        if (state_.compare_exchange_strong(expected,1,std::memory_order_acquire,std::memory_order_relaxed)) return;
    }
    while (state_.exchange(2,std::memory_order_acquire)!=0) state_.wait(2,std::memory_order_relaxed);
}
