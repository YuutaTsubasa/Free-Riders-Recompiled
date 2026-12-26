// SPDX-License-Identifier: GPL-3.0-or-later
#include "guest_xma.h"
#include "diagnostics.h"
#include <atomic>
#include <cstdlib>
#include <mutex>
#include <set>
namespace core {
namespace {
std::atomic<uint64_t> n_create{0},n_create_failed{0},n_release{0},n_physical{0},n_map_io{0},n_logged{0};
std::mutex site_mutex;
std::set<uint64_t> seen_sites;
bool logging() { const char* v=std::getenv("CORE_XMA_LOG"); return v && *v && *v!='0'; }
// True the first time (kind,caller) is seen; only evaluated while logging is on.
bool first_at_site(unsigned kind, uint32_t caller) {
    std::lock_guard lock(site_mutex);
    return seen_sites.insert((uint64_t(kind)<<32)|caller).second;
}
}
bool xma_stub_enabled() { const char* v=std::getenv("CORE_XMA_STUB"); return !(v && v[0]=='0' && !v[1]); }
uint32_t xma_physical_address(uint32_t virtual_address) { return virtual_address&0x1FFFFFFF; }
// E_OUTOFMEMORY is what the XDK returns when no hardware context is free. The guest caller (sub_827129F0)
// tests the result with a signed compare, releases what it created and returns the code to its caller.
uint32_t xma_create_context(uint32_t out, uint32_t caller) {
    n_create.fetch_add(1,std::memory_order_relaxed); n_create_failed.fetch_add(1,std::memory_order_relaxed);
    if (logging() && first_at_site(0,caller)) {
        n_logged.fetch_add(1,std::memory_order_relaxed);
        core::diagnostic_log("XMA_CREATE caller=0x%08X out=0x%08X result=0x%08X\n",caller,out,xma_no_context);
    }
    return xma_no_context;
}
void xma_release_context(uint32_t context, uint32_t caller) {
    n_release.fetch_add(1,std::memory_order_relaxed);
    if (logging() && first_at_site(1,caller)) {
        n_logged.fetch_add(1,std::memory_order_relaxed);
        core::diagnostic_log("XMA_RELEASE caller=0x%08X context=0x%08X\n",caller,context);
    }
}
uint32_t xma_mm_get_physical_address(uint32_t virtual_address, uint32_t caller) {
    const uint32_t physical=xma_physical_address(virtual_address);
    n_physical.fetch_add(1,std::memory_order_relaxed);
    if (logging() && first_at_site(2,caller)) {
        n_logged.fetch_add(1,std::memory_order_relaxed);
        core::diagnostic_log("XMA_MM_PHYS caller=0x%08X virtual=0x%08X physical=0x%08X\n",caller,virtual_address,physical);
    }
    return physical;
}
// NULL = mapping failed. No I/O space exists here; echoing the physical address would hand the guest a
// pointer into unrelated RAM.
uint32_t xma_mm_map_io_space(uint32_t flags, uint32_t physical, uint32_t bytes, uint32_t protect, uint32_t caller) {
    n_map_io.fetch_add(1,std::memory_order_relaxed);
    if (logging() && first_at_site(3,caller)) {
        n_logged.fetch_add(1,std::memory_order_relaxed);
        core::diagnostic_log("XMA_MM_MAPIO caller=0x%08X flags=0x%X physical=0x%08X bytes=0x%X protect=0x%X result=0x0\n",
            caller,flags,physical,bytes,protect);
    }
    return 0;
}
XmaCounts xma_counts() {
    return {n_create.load(),n_create_failed.load(),n_release.load(),n_physical.load(),n_map_io.load(),n_logged.load()};
}
void report_xma() {
    const auto c=xma_counts();
    if (!logging() || !(c.create||c.release||c.physical||c.map_io)) return;
    core::diagnostic_log("XMA_COUNTS create=%llu create_failed=%llu release=%llu mm_physical=%llu mm_map_io=%llu\n",
        c.create,c.create_failed,c.release,c.physical,c.map_io);
}
}
