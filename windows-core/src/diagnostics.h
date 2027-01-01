// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace core {
void diagnostic_log(const char* format, ...);
void flush_diagnostics();
// Call only after releasing guest/runtime locks; restores synchronous logging for A/B.
void flush_periodic_diagnostics();
}
