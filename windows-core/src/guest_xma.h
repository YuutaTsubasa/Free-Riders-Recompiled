// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
namespace core {
// Stage A XMA support: telemetry plus graceful failure, no decoder.
// Plain-argument logic so it is unit-testable without the guest runtime; imports.cpp holds the PPCContext thunks.
// CORE_XMA_LOG=1 logs the first call per guest call site and the totals at exit.
// CORE_XMA_STUB=0 restores the old behaviour (the four imports raise "unimplemented import").
bool xma_stub_enabled();
// XMACreateContext(out): always fails with E_OUTOFMEMORY and leaves *out untouched.
uint32_t xma_create_context(uint32_t out, uint32_t caller);
// XMAReleaseContext(context): void ABI, nothing to free.
void xma_release_context(uint32_t context, uint32_t caller);
// MmGetPhysicalAddress(address): 0xA0000000/0xC0000000/0xE0000000 views alias the low 512 MB.
uint32_t xma_physical_address(uint32_t virtual_address);
uint32_t xma_mm_get_physical_address(uint32_t virtual_address, uint32_t caller);
// MmMapIoSpace(flags, physical, bytes, protect): always NULL (mapping failed).
uint32_t xma_mm_map_io_space(uint32_t flags, uint32_t physical, uint32_t bytes, uint32_t protect, uint32_t caller);
constexpr uint32_t xma_no_context=0x8007000E;
struct XmaCounts { uint64_t create, create_failed, release, physical, map_io, logged_lines; };
XmaCounts xma_counts();
void report_xma();
}
