// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// S2 schema 1: design values, not a native-memory wire serialization.
#include "types.h"

namespace core::gfx::contract {
inline constexpr uint32_t trace_version = 1;
inline constexpr uint64_t max_record_payload = 64ull * 1024 * 1024;
enum class TraceRecordKind : uint32_t {
    definition = 1,
    packet = 2,
    frame_end = 3,
    completion_ticket = 4,
    completion_result = 5,
    footer = 6,
};
static_assert(sizeof(TraceRecordKind) == 4);
struct TraceHeader {
    uint8_t magic[8];
    uint32_t version;
    uint32_t header_bytes;
    uint32_t packet_schema;
    uint32_t block_schema;
    uint32_t flags;
    uint32_t shader_options_mask;
    uint8_t xex_sha256[32];
    uint8_t source_sha256[32];
    uint8_t m14_sha256[32];
    uint32_t translator_version;
    uint32_t timing_policy;
    uint64_t compiler_fingerprint;
    uint64_t cache_fingerprint;
    uint32_t guest_width;
    uint32_t guest_height;
    uint32_t internal_width;
    uint32_t internal_height;
    uint32_t window_width;
    uint32_t window_height;
    uint32_t simulation_rate_num;
    uint32_t simulation_rate_den;
    uint32_t presentation_rate_num;
    uint32_t presentation_rate_den;
    uint8_t route_sha256[32];
    uint64_t input_seed;
    uint64_t record_count;
    uint64_t reserved;
    uint64_t checksum;
};
static_assert(sizeof(TraceHeader) == 256);
static_assert(std::is_standard_layout_v<TraceHeader> && std::is_trivially_copyable_v<TraceHeader>);
static_assert(offsetof(TraceHeader, magic) == 0);
static_assert(offsetof(TraceHeader, version) == 8);
static_assert(offsetof(TraceHeader, header_bytes) == 12);
static_assert(offsetof(TraceHeader, packet_schema) == 16);
static_assert(offsetof(TraceHeader, block_schema) == 20);
static_assert(offsetof(TraceHeader, flags) == 24);
static_assert(offsetof(TraceHeader, shader_options_mask) == 28);
static_assert(offsetof(TraceHeader, xex_sha256) == 32);
static_assert(offsetof(TraceHeader, source_sha256) == 64);
static_assert(offsetof(TraceHeader, m14_sha256) == 96);
static_assert(offsetof(TraceHeader, translator_version) == 128);
static_assert(offsetof(TraceHeader, timing_policy) == 132);
static_assert(offsetof(TraceHeader, compiler_fingerprint) == 136);
static_assert(offsetof(TraceHeader, cache_fingerprint) == 144);
static_assert(offsetof(TraceHeader, guest_width) == 152);
static_assert(offsetof(TraceHeader, guest_height) == 156);
static_assert(offsetof(TraceHeader, internal_width) == 160);
static_assert(offsetof(TraceHeader, internal_height) == 164);
static_assert(offsetof(TraceHeader, window_width) == 168);
static_assert(offsetof(TraceHeader, window_height) == 172);
static_assert(offsetof(TraceHeader, simulation_rate_num) == 176);
static_assert(offsetof(TraceHeader, simulation_rate_den) == 180);
static_assert(offsetof(TraceHeader, presentation_rate_num) == 184);
static_assert(offsetof(TraceHeader, presentation_rate_den) == 188);
static_assert(offsetof(TraceHeader, route_sha256) == 192);
static_assert(offsetof(TraceHeader, input_seed) == 224);
static_assert(offsetof(TraceHeader, record_count) == 232);
static_assert(offsetof(TraceHeader, reserved) == 240);
static_assert(offsetof(TraceHeader, checksum) == 248);
struct TraceRecordHeader {
    TraceRecordKind kind;
    uint32_t flags;
    uint64_t payload_bytes;
    uint64_t logical_frame_id;
    uint64_t sequence;
    uint64_t ordinal;
    uint64_t checksum;
};
static_assert(sizeof(TraceRecordHeader) == 48);
static_assert(std::is_standard_layout_v<TraceRecordHeader> && std::is_trivially_copyable_v<TraceRecordHeader>);
static_assert(offsetof(TraceRecordHeader, kind) == 0);
static_assert(offsetof(TraceRecordHeader, flags) == 4);
static_assert(offsetof(TraceRecordHeader, payload_bytes) == 8);
static_assert(offsetof(TraceRecordHeader, logical_frame_id) == 16);
static_assert(offsetof(TraceRecordHeader, sequence) == 24);
static_assert(offsetof(TraceRecordHeader, ordinal) == 32);
static_assert(offsetof(TraceRecordHeader, checksum) == 40);
struct TraceFrameEnd {
    uint64_t logical_frame_id;
    uint64_t first_sequence;
    uint64_t last_sequence;
    uint64_t packet_count;
    uint64_t definition_count;
    uint64_t snapshot_bytes;
    uint64_t draw_count;
    uint64_t clear_count;
    uint64_t resolve_count;
    uint64_t upload_count;
    uint64_t readback_count;
    uint64_t release_count;
    uint64_t checksum;
    uint32_t flags;
    uint32_t reserved;
};
static_assert(sizeof(TraceFrameEnd) == 112);
static_assert(std::is_standard_layout_v<TraceFrameEnd> && std::is_trivially_copyable_v<TraceFrameEnd>);
static_assert(offsetof(TraceFrameEnd, logical_frame_id) == 0);
static_assert(offsetof(TraceFrameEnd, first_sequence) == 8);
static_assert(offsetof(TraceFrameEnd, last_sequence) == 16);
static_assert(offsetof(TraceFrameEnd, packet_count) == 24);
static_assert(offsetof(TraceFrameEnd, definition_count) == 32);
static_assert(offsetof(TraceFrameEnd, snapshot_bytes) == 40);
static_assert(offsetof(TraceFrameEnd, draw_count) == 48);
static_assert(offsetof(TraceFrameEnd, clear_count) == 56);
static_assert(offsetof(TraceFrameEnd, resolve_count) == 64);
static_assert(offsetof(TraceFrameEnd, upload_count) == 72);
static_assert(offsetof(TraceFrameEnd, readback_count) == 80);
static_assert(offsetof(TraceFrameEnd, release_count) == 88);
static_assert(offsetof(TraceFrameEnd, checksum) == 96);
static_assert(offsetof(TraceFrameEnd, flags) == 104);
static_assert(offsetof(TraceFrameEnd, reserved) == 108);
struct TraceFooter {
    uint64_t record_count;
    uint64_t frame_count;
    uint64_t packet_count;
    uint64_t definition_count;
    uint64_t checksum;
    uint32_t flags;
    uint32_t reserved;
};
static_assert(sizeof(TraceFooter) == 48);
static_assert(std::is_standard_layout_v<TraceFooter> && std::is_trivially_copyable_v<TraceFooter>);
static_assert(offsetof(TraceFooter, record_count) == 0);
static_assert(offsetof(TraceFooter, frame_count) == 8);
static_assert(offsetof(TraceFooter, packet_count) == 16);
static_assert(offsetof(TraceFooter, definition_count) == 24);
static_assert(offsetof(TraceFooter, checksum) == 32);
static_assert(offsetof(TraceFooter, flags) == 40);
static_assert(offsetof(TraceFooter, reserved) == 44);
}
