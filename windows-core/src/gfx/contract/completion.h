// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// S2 schema 1: design values, not a native-memory wire serialization.
#include "types.h"

namespace core::gfx::contract {
enum class CompletionKind : uint32_t {
    readback = 1,
    callback = 2,
    flush = 3,
    device_create = 4,
    device_reset = 5,
    shutdown = 6,
};
static_assert(sizeof(CompletionKind) == 4);
enum class CompletionStatus : uint32_t {
    pending = 0,
    complete = 1,
    cancelled = 2,
    failed = 3,
};
static_assert(sizeof(CompletionStatus) == 4);
struct CompletionTicket {
    CompletionTicketId id;
    ResourceVersionId version;
    uint64_t producer_dependency;
    uint64_t published_cutoff;
    AllocationId allocation;
    uint64_t byte_offset;
    uint64_t byte_length;
    ByteBlobId control_payload;
    CompletionKind kind;
    uint32_t callback_type;
    uint32_t callback_pc;
    uint32_t callback_context;
    ProvenanceId provenance;
    CaptureBatchId capture_batch_id;
};
static_assert(sizeof(CompletionTicket) == 96);
static_assert(std::is_standard_layout_v<CompletionTicket> && std::is_trivially_copyable_v<CompletionTicket>);
static_assert(offsetof(CompletionTicket, id) == 0);
static_assert(offsetof(CompletionTicket, version) == 8);
static_assert(offsetof(CompletionTicket, producer_dependency) == 16);
static_assert(offsetof(CompletionTicket, published_cutoff) == 24);
static_assert(offsetof(CompletionTicket, allocation) == 32);
static_assert(offsetof(CompletionTicket, byte_offset) == 40);
static_assert(offsetof(CompletionTicket, byte_length) == 48);
static_assert(offsetof(CompletionTicket, control_payload) == 56);
static_assert(offsetof(CompletionTicket, kind) == 64);
static_assert(offsetof(CompletionTicket, callback_type) == 68);
static_assert(offsetof(CompletionTicket, callback_pc) == 72);
static_assert(offsetof(CompletionTicket, callback_context) == 76);
static_assert(offsetof(CompletionTicket, provenance) == 80);
static_assert(offsetof(CompletionTicket, capture_batch_id) == 88);
struct CompletionResult {
    CompletionTicketId id;
    ByteBlobId bytes;
    uint64_t fence_value;
    CompletionStatus status;
    uint32_t error_code;
};
static_assert(sizeof(CompletionResult) == 32);
static_assert(std::is_standard_layout_v<CompletionResult> && std::is_trivially_copyable_v<CompletionResult>);
static_assert(offsetof(CompletionResult, id) == 0);
static_assert(offsetof(CompletionResult, bytes) == 8);
static_assert(offsetof(CompletionResult, fence_value) == 16);
static_assert(offsetof(CompletionResult, status) == 24);
static_assert(offsetof(CompletionResult, error_code) == 28);
}
