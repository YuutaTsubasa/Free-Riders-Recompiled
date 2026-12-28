#pragma once
#include <cstddef>
#include <cstring>
#include <cstdint>

namespace sfr {
// A lwarx/ldarx reservation belongs to the host thread that made it, as each
// console core has its own: guest threads running at once must not see
// each other's. Active when owner is the id of the GuestMemory it was made
// in (never 0; ids are not reused, unlike addresses of destroyed instances).
// version is the reservation stripe's count of successful conditional stores
// when the reservation was made (see guest_memory.cpp).
struct GuestReservation {
    uint64_t owner = 0;
    uint64_t address = 0, value = 0, version = 0;
    uint8_t size = 0;
};

struct GuestEntryState {
    // The permit needs one checkpoint in every few dozen (guest_checkpoint).
    uint32_t checkpoint_countdown = 0;
    // The function this thread entered last (named when it stops).
    uint32_t current_address = 0;
    // The sixteen bytes every function entry tests at once (needs_full_entry):
    // while all of them are zero, an entry that is no hook only checkpoints
    // and names itself.
    //
    // A guest inside a hooked call that attached it to the permit, and one
    // holding the graphics lock for a graphics hook or the input lock for an
    // input hook: the guest stack pointer at the outermost one's entry
    // (diagnostic_main.cpp's parallel_function_entry).
    uint32_t hook_stack_pointer = 0;
    uint32_t graphics_stack_pointer = 0;
    uint32_t input_stack_pointer = 0;
    // Whether anything wants to see every entry: the entry diagnostics, a
    // reach log, an audit. Until a thread sets it from what applies, every
    // entry takes the full path.
    bool watched = true;
    // A guest attached by a slow access, to detach at its next entry.
    bool detach_at_entry = false;
    uint16_t unused = 0;
    // The menu lock's stack pointer (SFR_MENU_HOOK): HookScope releases it,
    // entries inside the hook need not see it.
    uint32_t menu_stack_pointer = 0;
    // Hooks this thread is inside (HookScope): the outermost one's return
    // gives back what its entry took.
    uint32_t hook_depth = 0;
    // A guest running beside the permit rather than holding it.
    bool parallel = false;
    // The graphics lock kept from one graphics hook to the next
    // (SFR_GRAPHICS_LOCK_DEFER, diagnostic_main.cpp's graphics_lock_defer):
    // held outside every hook until the thread reaches anything that may
    // wait or take another lock. graphics_keep: this thread may keep it.
    bool graphics_kept = false;
    bool graphics_keep = false;
    // One test instead of one for each field: this runs at every guest
    // function entry, millions of times a second.
    bool needs_full_entry() const {
        uint64_t words[2];
        std::memcpy(words, &hook_stack_pointer, sizeof words);
        return (words[0] | words[1]) != 0;
    }
};
static_assert(offsetof(GuestEntryState, input_stack_pointer) == offsetof(GuestEntryState, hook_stack_pointer) + 8 &&
              offsetof(GuestEntryState, menu_stack_pointer) == offsetof(GuestEntryState, hook_stack_pointer) + 16,
              "needs_full_entry reads the sixteen bytes from hook_stack_pointer");

// A function entry and its scalar stores repeatedly consult both records.
// One TLS object lets ARM64 keep a single resolved address across those
// accesses. Separate TLS variables made a four-register save resolve TLS
// six times on Android. Each host thread still owns both records independently.
struct GuestThreadState {
    GuestEntryState entry;
    GuestReservation reservation;
    // The host thread that bound a context to this state (its system thread
    // identity), so a context used on another thread is caught without
    // asking TLS (diagnostic_main.cpp's enter_function_observed).
    uint64_t host_thread = 0;
    // The last full check that a lwarx/ldarx/stwcx./stdcx. runs on its own
    // guest thread (diagnostic_main.cpp's reservation_state): the context,
    // memory and processor block it found, and the uses since. Here rather
    // than in thread_locals, which on Android are calls to the linker's TLS
    // resolver: a race worker paid it several times for each reserved access
    // (Issue #515).
    const void* reservation_context = nullptr;
    const void* reservation_memory = nullptr;
    uint32_t reservation_pcr = 0, reservation_uses = 0;
};
inline thread_local GuestThreadState guest_thread_state;
}
