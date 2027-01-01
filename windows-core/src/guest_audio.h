// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
struct PPCContext;
namespace core {
void audio_register(PPCContext&);
void audio_unregister(PPCContext&);
void audio_submit(PPCContext&);
struct AudioCounts { uint64_t requested, submitted; };
AudioCounts audio_counts();
bool wait_audio_started(uint32_t milliseconds);
void report_audio();
void shutdown_audio();
}
