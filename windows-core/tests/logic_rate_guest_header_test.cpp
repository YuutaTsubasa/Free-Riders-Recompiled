// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime.h"
#if !CORE_FAST_GUEST_MEMORY || !defined(zero)
#error This probe must use the generated guest's fast-memory helper macros.
#endif
#include "logic_rate_guest.h"

int main() {
    const auto state=core::logic_rate_snapshot();
    return state.rate!=1 || !state.aligned || state.counter(56,123)!=123 ||
        state.ordinal(68,456)!=456 || !state.playback_step();
}
