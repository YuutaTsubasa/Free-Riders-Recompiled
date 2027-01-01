// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "race_progress.h"
#include <atomic>
namespace core {
void race_constructed(uint32_t object);
void race_updated(uint32_t controller);
void race_step_completed();
bool race_telemetry_enabled();
#ifdef CORE_IMPORT_METRICS
extern std::atomic<bool> analysis_race;
extern std::atomic<bool> race_load_done;
bool race_measurement_mode();
GameplayProgress race_snapshot();
void observe_race_input();
void check_race_lifetime();
#endif
}
