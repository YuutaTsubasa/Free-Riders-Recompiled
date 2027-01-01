// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// S2 schema 1: design values, not a native-memory wire serialization.
#include <cstdint>

namespace core::gfx::contract {
inline constexpr uint32_t vs_float_offset = 1920, ps_float_offset = 6016, float_bytes = 4096;
inline constexpr uint32_t vs_bool_offset = 10112, ps_bool_offset = 10128;
inline constexpr uint32_t vs_loop_offset = 2535 * 4 + 4, ps_loop_offset = 2551 * 4 + 4;
inline constexpr uint32_t loop_slots = 16;
constexpr int32_t loop_lane(uint32_t packed, uint32_t lane) {
    const uint32_t byte = (packed >> (lane * 8)) & 255;
    return int32_t(byte) - ((byte & 128) ? 256 : 0);
}
static_assert(vs_loop_offset == 10144 && ps_loop_offset == 10208);
static_assert(vs_loop_offset + (loop_slots - 1) * 4 == 10204);
static_assert(ps_loop_offset + (loop_slots - 1) * 4 == 10268);
}
