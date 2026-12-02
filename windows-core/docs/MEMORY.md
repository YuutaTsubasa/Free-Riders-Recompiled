# Guest memory and write tracking

Reserve one contiguous 4 GiB address space. Commit pages only at image load,
thread bootstrap and heap allocation, using MEM_COMMIT/PAGE_READWRITE. The
reservation uses MEM_WRITE_WATCH in every capture mode, including off. No
capture hook, VirtualProtect, guard-page rearming, or write-fault handler
participates in stores. The physical allocation skeleton is a page-aligned
bump heap in the guest physical virtual range; freeing and console alias maps
are deferred until an implemented boot import needs them.
Its arena follows the reference physical view, starting at E0000000 and ending
before the reserved top window. Physical range restrictions beyond the title's
unbounded request are rejected. Write-combined requests use ordinary backing,
as in the reference heap mode; no GPU mapping is created.

The boot allocator also tracks separate virtual arenas and supports reserve,
commit and commit within an owned reservation. Import pointer validation and
`committed_bytes` use an independent commit bit in each atomic page entry.
Mapping mutations serialize under the heap mutex; successful native commits
publish with release and queries load with acquire. Decommit clears only the
commit bit; release clears both attributes. Protection updates preserve the
commit bit with atomic RMW. `CORE_MEMORY_SELF_CHECK` (off by default) compares
the table with VirtualQuery only at stable mapping mutations or construction.
Fixed new reservations, top-down allocation and native protection changes
remain unimplemented.

Commit queries do not pin lifetime or provide a consistent multi-page snapshot.
Callers must retain the mapped object's lifetime across access. Asynchronous
file outputs keep their existing heap-locked pins to exclude decommit/release.

`MmQueryAddressProtect` reads an atomic logical attribute per 4 KiB page.
Physical allocations retain their requested cache modifiers; virtual reservations
report their requested read/write profile, including before commit. XEX security
page descriptors supply image read-only/data attributes, validated in full before
publication. These attributes answer guest queries and never call VirtualProtect
or install read-only-word providers. CPU backing remains read/write.

`watch` returns a page-version baseline. `capture_write_versions` takes another
baseline; `written_since` compares completed tracked writes with that baseline.
Snapshots cover partial boundary pages and reject wrapping ranges. They are
invalidation tokens, not consistent byte snapshots: consumers must synchronize
with producers before copying or comparing, and cannot use a version check to
make an unsynchronized byte read safe. Counters are monotonic unsigned epochs;
wrap after the full counter space is not handled in this skeleton.

With fast memory enabled, generated scalar/vector/cache-zero stores use the
flat `base()` directly in both capture off and production. Capture never adds
page lookups, counters, barriers or helper overrides to those stores. Windows
write watch observes direct-base writes as well as writes through the memory API.
The older page-version API above applies to the mutex reference backend only.
`write_direct` preflights a file destination, holds its reservation stripes in a
fixed order and performs one host read directly into the guest buffer, marking
reference versions even if a host read partially fails.
Generated vector
loads still read the mapped bytes directly; concurrent access to the same
guest object requires guest synchronization.

Capture compares the device's 24,204 bytes in 64-byte chunks once per draw.
Declarations and texture headers are compared as small byte ranges. Physical
buffer/texture ranges read owner-thread page epochs published by GetWriteWatch
with WRITE_WATCH_FLAG_RESET at EndFrame. Observed/written ranges in each tracked
allocation are batched from their first to last observed byte, then adjacent
allocation batches are merged. Gaps inside those bounds are queried too; capacity
outside them is not. The output capacity is the number of queried pages.
`watch_pages` reports queried pages, `dirty_pages` returned pages.
`watch_frame_queries` and `watch_writer_queries` split actual OS calls; their sum
is `watch_queries`. One logical frame poll can contain several allocation queries.
A completed full-allocation writer also polls that allocation once, then compares
and patches only its dirty pages. Draws and UP/raw-source observations do not poll.
Write-watch granularity is 4 KiB. Stamp checks use page/group epochs;
repeated checks in the same segment take a constant-time epoch check. B4f gates
consumption comparisons by dirty byte intervals retained across draws. Only the
consumed intersection is compared, page by page; the remainder stays dirty,
even for a second span on the same page. Clean production/cost ranges read no
guest payload bytes. Completed writer snapshots establish clean bytes immediately.
UP/raw sources
compare their bounded bytes directly. First use owns only the consumed span,
leaving unused allocation capacity unknown; it does not snapshot the whole allocation.
GPU-only versions retain a separate CPU
comparison baseline; those bytes do not establish GPU output. Only changed
pages publish new immutable versions. Already unclassified exterior content
stays unclassified until a completed writer establishes it. These observations
require the same guest synchronization and allocation lifetime as the draw;
write watch is not a synchronization primitive. Retained leases pin immutable
blocks through owner-thread reference counts and keep their pool alive, so later
guest overwrites or write-watch resets cannot alter copied bytes. Collection
releases expired roots and newly unreachable blocks without scanning live block
graphs. A small root cannot pin dead arena siblings. `live_bytes` equals charged
block storage; pool/index capacity and process RSS are separate measurements.
B4f's owner decision relies on the console usage contract: pending draw inputs
change only through synchronized writers. Unhooked between-draw writes are
missing-writer-hook bugs. Diagnostic mode fully verifies every consumed range,
counts `contract_violations` per frame/run and logs the first eight with PC,
address and size. It owns verification baselines for unknown/GPU bytes without
classifying their content. Production/cost have no verification pass or counters.
Draw polling remains disabled: draw_watch_queries/draw_watch_pages/draw_watch_ms
are zero. GP/TA diagnostic evidence remains required; see the B4f section of
[S2_CONTRACT.md](S2_CONTRACT.md).
See `tests/capture_test.cpp` for synthetic ownership and dirty-state checks.

Reached `NtFreeVirtualMemory` MEM_DECOMMIT requests validate one owned virtual
reservation, rounded arena alignment and outputs outside the discarded range.
Native decommit holds the touched reservation stripes in order, invalidates
their tokens and page versions, and keeps reservation/protection metadata.
Recommit returns zeroed pages. Reached MEM_RELEASE requires the exact region
base and zero input size, returns the original base and full region size, then
removes reservation/protection metadata after native decommit. The flat host
4 GiB reservation remains intact.

Asynchronous file reads retain pins for the destination and eight-byte IO
status block. Decommit/release reject overlap with any live pin before changing
backing. Native overlapped IO writes directly into the guest buffer; a Windows
thread-pool worker sleeps in GetOverlappedResult, publishes tracked big-endian
status/byte count, releases pins, then signals the retained guest event. There
is no staging copy, polling or guest execution permit. Buffered and unbuffered
read profiles are supported; unbuffered requests validate native sector and
buffer alignment. Guest APC reads still stop explicitly because none was reached.

The null audio driver uses one additional guest system thread with the same
PCR, KTHREAD, TLS, stack, native-handle retention and CPU accounting as game
workers. It requests 256-sample, six-channel frames at 48 kHz. A high-resolution
waitable timer sleeps to each deadline; bounded catch-up follows upstream's
32-frame/500 ms profile. Unregistered clients sleep on an event. Submitted
6144-byte ranges are checked and consumed without copies, downmixing or output.
The original callback receives the reference's wrapped context word at stack
top minus eight. No guest function is replaced to provide this service.
As in upstream diagnostic_main.cpp, the XMA register range `0x7FEA0000..0x7FEA1FFF`
has ordinary zero-initialized RAM backing. There is no XMA hardware decoder,
computed provider, read-only guard, or protection trap.

shortcut: released virtual addresses are not reused by the bump allocator,
add free-range reuse if observed allocation churn exhausts an arena.

A striped reservation table locks individual reservation granules. Every
tracked write invalidates the corresponding stripe version; load-reserved and
store-conditional share that lock and keep tokens in thread-local state.
Stripe collisions may cause conservative reservation failure. Successful
conditional stores update page versions. There is no global execution lock.

shortcut: all tracked stores take a stripe mutex and advance page versions,
profile a playable boot before adding watched-page filtering or lock-free
fast paths. This batch makes no CPU performance claim. The S0 kernel/ntdll
cost attribution remains unverified; avoiding fault-driven tracking does not
prove that it caused the old build's cost.
