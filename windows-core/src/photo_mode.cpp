// SPDX-License-Identifier: GPL-3.0-or-later
#include "photo_mode.h"
#include "diagnostics.h"
#include "live/photo_mode.h"

void core::photo_mode_request_enter() {
    diagnostic_log("LIVE photo_mode request source=ring\n");
    live::photo::mode.request();
}
