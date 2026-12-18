// SPDX-License-Identifier: GPL-3.0-or-later
// Compile-only: layout and constexpr contract fixtures run in every build.
#include "../src/gfx/contract/blocks.h"
#include "../src/gfx/contract/completion.h"
#include "../src/gfx/contract/packets.h"
#include "../src/gfx/contract/shadow.h"
#include "../src/gfx/contract/trace.h"
#include <array>
#include <span>

namespace c = core::gfx::contract;
static_assert(!std::is_same_v<c::AllocationId, c::ResourceId>);
static_assert(!std::is_same_v<c::ShaderProgramId, c::ByteBlobId>);
static_assert(sizeof(c::DrawPacket) == 128 && alignof(c::DrawPacket) == 64);
static_assert(offsetof(c::DrawPacket, state_id) == 32);
static_assert(offsetof(c::DrawPacket, primitive) == 80);
static_assert(offsetof(c::DrawPacket, base_vertex) == 100);
static_assert(offsetof(c::DrawPacket, provenance_id) == 112);
static_assert(offsetof(c::DrawPacket, capture_batch_id) == 120);
static_assert(c::raw_fetch_option == 1 && c::normal_option == 2 && c::alpha_option == 4);
static_assert((c::raw_fetch_option | c::alpha_option) == 5);
static_assert(c::ring_capacity == 4096 && c::max_working_frames == 2 && c::retained_frames == 1);
static_assert(sizeof(c::TraceHeader) == 256 && sizeof(c::TraceRecordHeader) == 48);

// Original setters pre-increment the destination and keep the low byte of
// each of the first three input lanes. M7's legacy upload sign-extends lanes.
constexpr uint32_t packed = (0x7fu << 16) | (0x80u << 8) | 0xffu;
static_assert(c::loop_lane(packed, 0) == -1);
static_assert(c::loop_lane(packed, 1) == -128);
static_assert(c::loop_lane(packed, 2) == 127);
static_assert(c::loop_lane(packed, 3) == 0);
static_assert(c::loop_lane(0x80808080u, 3) == -128);
static_assert(c::vs_loop_offset != 10140);
static_assert(c::vs_loop_offset + 16 * 4 == c::ps_loop_offset);
static_assert(c::ps_loop_offset + 16 * 4 == 10272);

static_assert(c::packet_schema == 1 && c::block_schema == 5 && c::trace_version == 1);
static_assert(sizeof(c::SurfaceView) == 128 && offsetof(c::SurfaceView, header_bytes) == 96);
static_assert(sizeof(c::TextureView) == 248 && offsetof(c::TextureView, header_bytes) == 176);
static_assert(offsetof(c::SurfaceView, header_source_address) == 88 && offsetof(c::SurfaceView, header_present) == 92);
static_assert(offsetof(c::TextureView, header_source_address) == 168 && offsetof(c::TextureView, header_present) == 172);
static_assert(uint32_t(c::StateField::depth_clip) == 44);
static_assert(uint32_t(c::StateField::two_sided_stencil_enable) == 45);
static_assert(uint32_t(c::StateField::back_stencil_reference) == 46);
static_assert(uint32_t(c::StateField::back_stencil_read_mask) == 47);
static_assert(uint32_t(c::StateField::back_stencil_write_mask) == 48);
static_assert(sizeof(c::ResolveRecipe) == 192 && sizeof(c::RawArgument) == 16);

static_assert(sizeof(c::ResourceVersion)==120 && offsetof(c::ResourceVersion,writer)==96 && offsetof(c::ResourceVersion,initialized_ranges)==104);
static_assert(sizeof(c::StateBlock)==144 && offsetof(c::StateBlock,unclassified)==136);
static_assert(sizeof(c::ConstantBlock)==64 && offsetof(c::ConstantBlock,raw_writes)==48);
static_assert(sizeof(c::VertexSet)==72 && offsetof(c::VertexSet,up_bytes)==64);
static_assert(offsetof(c::TextureView,fetch_bytes)==200 && offsetof(c::TextureView,base_capture)==224 && offsetof(c::TextureView,mip_capture)==240);
static_assert(offsetof(c::SurfaceView,header_tail_bytes)==120);
static_assert(sizeof(c::FrameInfo)==136 && offsetof(c::FrameInfo,callbacks)==120);
static_assert(uint32_t(c::StorageKind::unclassified)==5 && uint32_t(c::ContentOrigin::unclassified)==5);

namespace {
// Fixture codec covers only the new association suffix, not I's full trace reader.
using OperandWire = std::array<uint8_t, 32>;
template<size_t N>
constexpr void put_le(OperandWire& wire, size_t offset, uint64_t value) {
    for (size_t i = 0; i < N; ++i) wire[offset + i] = uint8_t(value >> (8 * i));
}
template<size_t N>
constexpr uint64_t get_le(const OperandWire& wire, size_t offset) {
    uint64_t value = 0;
    for (size_t i = 0; i < N; ++i) value |= uint64_t(wire[offset + i]) << (8 * i);
    return value;
}
constexpr OperandWire encode_operands(const c::ResolveRecipe& recipe) {
    OperandWire wire{};
    put_le<4>(wire, 0, recipe.vector_source_address);
    put_le<4>(wire, 4, recipe.vector_present);
    put_le<8>(wire, 8, recipe.vector_bytes.value);
    put_le<4>(wire, 16, recipe.descriptor_source_address);
    put_le<4>(wire, 20, recipe.descriptor_present);
    put_le<8>(wire, 24, recipe.descriptor_bytes.value);
    return wire;
}
constexpr void decode_operands(const OperandWire& wire, c::ResolveRecipe& recipe) {
    recipe.vector_source_address = uint32_t(get_le<4>(wire, 0));
    recipe.vector_present = uint32_t(get_le<4>(wire, 4));
    recipe.vector_bytes.value = get_le<8>(wire, 8);
    recipe.descriptor_source_address = uint32_t(get_le<4>(wire, 16));
    recipe.descriptor_present = uint32_t(get_le<4>(wire, 20));
    recipe.descriptor_bytes.value = get_le<8>(wire, 24);
}
constexpr bool operand_round_trips() {
    for (uint32_t vector = 0; vector <= 1; ++vector) {
        for (uint32_t descriptor = 0; descriptor <= 1; ++descriptor) {
            c::ResolveRecipe recipe{};
            recipe.vector_present = vector;
            recipe.vector_source_address = vector ? 0x12345670u : 0;
            recipe.vector_bytes.value = vector ? 0x0102030405060708ull : 0;
            recipe.descriptor_present = descriptor;
            recipe.descriptor_source_address = descriptor ? 0x87654321u : 0;
            recipe.descriptor_bytes.value = descriptor ? 0x1112131415161718ull : 0;
            const auto wire = encode_operands(recipe);
            // Literal wire oracle catches symmetric encoder/decoder mistakes.
            const OperandWire expected{
                uint8_t(vector ? 0x70 : 0), uint8_t(vector ? 0x56 : 0),
                uint8_t(vector ? 0x34 : 0), uint8_t(vector ? 0x12 : 0),
                uint8_t(vector), 0, 0, 0,
                uint8_t(vector ? 8 : 0), uint8_t(vector ? 7 : 0),
                uint8_t(vector ? 6 : 0), uint8_t(vector ? 5 : 0),
                uint8_t(vector ? 4 : 0), uint8_t(vector ? 3 : 0),
                uint8_t(vector ? 2 : 0), uint8_t(vector ? 1 : 0),
                uint8_t(descriptor ? 0x21 : 0), uint8_t(descriptor ? 0x43 : 0),
                uint8_t(descriptor ? 0x65 : 0), uint8_t(descriptor ? 0x87 : 0),
                uint8_t(descriptor), 0, 0, 0,
                uint8_t(descriptor ? 0x18 : 0), uint8_t(descriptor ? 0x17 : 0),
                uint8_t(descriptor ? 0x16 : 0), uint8_t(descriptor ? 0x15 : 0),
                uint8_t(descriptor ? 0x14 : 0), uint8_t(descriptor ? 0x13 : 0),
                uint8_t(descriptor ? 0x12 : 0), uint8_t(descriptor ? 0x11 : 0)};
            c::ResolveRecipe decoded{};
            decode_operands(wire, decoded);
            if (wire != expected || decoded.vector_source_address != recipe.vector_source_address ||
                decoded.vector_present != vector || decoded.vector_bytes.value != recipe.vector_bytes.value ||
                decoded.descriptor_source_address != recipe.descriptor_source_address ||
                decoded.descriptor_present != descriptor ||
                decoded.descriptor_bytes.value != recipe.descriptor_bytes.value) return false;
        }
    }
    return true;
}
static_assert(operand_round_trips());

// Fixed fixture registry models owned ByteBlob payloads; framing/hashes belong to B/I.
struct OwnedBlob {
    c::ByteBlobId id;
    c::BlockKind kind;
    uint32_t length;
    std::array<uint8_t, 64> bytes;
};
struct Capture {
    c::ResolveRecipe recipe;
    std::array<c::RawArgument, 2> arguments;
    std::array<OwnedBlob, 2> blobs;
};
constexpr Capture capture(const std::array<uint8_t, 16>& vector,
                          const std::array<uint8_t, 64>& descriptor, uint64_t first_id) {
    Capture result{};
    result.recipe.header = {first_id + 2, c::BlockKind::resolve_recipe, c::block_schema,
                            sizeof(c::ResolveRecipe) + 2 * sizeof(c::RawArgument),
                            sizeof(c::ResolveRecipe), 0};
    result.recipe.raw_arguments = {sizeof(c::ResolveRecipe), 2, sizeof(c::RawArgument),
                                   2 * sizeof(c::RawArgument)};
    result.arguments = {{{10, 0, 0x100fu}, {0x10000u + 100, 0, 0x2003u}}};
    result.recipe.vector_source_address = uint32_t(result.arguments[0].value) & ~15u;
    result.recipe.vector_present = 1;
    result.recipe.vector_bytes = {first_id};
    result.recipe.descriptor_source_address = uint32_t(result.arguments[1].value);
    result.recipe.descriptor_present = 1;
    result.recipe.descriptor_bytes = {first_id + 1};
    result.blobs[0] = {{first_id}, c::BlockKind::byte_blob, 16, {}};
    for (size_t i = 0; i < vector.size(); ++i) result.blobs[0].bytes[i] = vector[i];
    result.blobs[1] = {{first_id + 1}, c::BlockKind::byte_blob, 64, descriptor};
    decode_operands(encode_operands(result.recipe), result.recipe);
    return result;
}
constexpr bool valid_association(uint32_t address, uint32_t present, c::ByteBlobId id,
                                 uint32_t length, std::span<const OwnedBlob> blobs) {
    if (present == 0) return address == 0 && id.value == 0;
    if (present != 1 || id.value == 0) return false;
    for (const auto& blob : blobs) {
        if (blob.id.value == id.value)
            return blob.kind == c::BlockKind::byte_blob && blob.length == length;
    }
    return false;
}
enum class OperandStatus { invalid, inspect_only, replayable };
// Tests only the new operand rules, assuming the rest of the recipe was validated.
constexpr OperandStatus operand_status(const Capture& captured, std::span<const OwnedBlob> blobs) {
    const auto& recipe = captured.recipe;
    const auto r10 = uint32_t(captured.arguments[0].value);
    const auto descriptor = uint32_t(captured.arguments[1].value);
    if (!valid_association(recipe.vector_source_address, recipe.vector_present, recipe.vector_bytes, 16, blobs) ||
        !valid_association(recipe.descriptor_source_address, recipe.descriptor_present, recipe.descriptor_bytes, 64, blobs) ||
        recipe.vector_present != uint32_t(r10 != 0) || recipe.vector_source_address != (r10 & ~15u) ||
        recipe.descriptor_present != uint32_t(descriptor != 0) || recipe.descriptor_source_address != descriptor ||
        recipe.verified > 1) return OperandStatus::invalid;
    return recipe.verified ? OperandStatus::replayable : OperandStatus::inspect_only;
}
constexpr bool overwrite_regression() {
    const auto retained = [] {
        std::array<uint8_t, 16> vector{};
        std::array<uint8_t, 64> descriptor{};
        for (size_t i = 0; i < vector.size(); ++i) vector[i] = uint8_t(i);
        for (size_t i = 0; i < descriptor.size(); ++i) descriptor[i] = uint8_t(32 + i);
        const auto a = capture(vector, descriptor, 1);
        vector.fill(0xa5);
        descriptor.fill(0x5a);
        const auto b = capture(vector, descriptor, 4);
        return std::array{a, b};
    }(); // Guest storage is gone before inspecting retained owned payloads.
    const auto& a = retained[0];
    const auto& b = retained[1];
    const std::array registry{a.blobs[0], a.blobs[1], b.blobs[0], b.blobs[1]};
    if (a.recipe.vector_source_address != b.recipe.vector_source_address ||
        a.recipe.descriptor_source_address != b.recipe.descriptor_source_address ||
        a.recipe.vector_bytes.value == b.recipe.vector_bytes.value ||
        a.recipe.descriptor_bytes.value == b.recipe.descriptor_bytes.value ||
        operand_status(a, registry) != OperandStatus::inspect_only ||
        operand_status(b, registry) != OperandStatus::inspect_only) return false;
    for (size_t i = 0; i < 16; ++i)
        if (registry[0].bytes[i] != i || registry[2].bytes[i] != 0xa5) return false;
    for (size_t i = 0; i < 64; ++i)
        if (registry[1].bytes[i] != 32 + i || registry[3].bytes[i] != 0x5a) return false;
    return true;
}
static_assert(overwrite_regression());

constexpr bool operand_validation() {
    const auto captured = capture({}, {}, 1);
    if (operand_status(captured, {}) != OperandStatus::invalid) return false;
    for (size_t operand = 0; operand < 2; ++operand) {
        auto bad = captured;
        bad.blobs[operand].id = {}; // Missing referenced definition.
        if (operand_status(bad, bad.blobs) != OperandStatus::invalid) return false;
        bad = captured;
        bad.blobs[operand].kind = c::BlockKind::resource;
        if (operand_status(bad, bad.blobs) != OperandStatus::invalid) return false;
        for (const uint32_t length : {0u, 15u, 17u, 63u, 65u}) {
            bad = captured;
            bad.blobs[operand].length = length;
            if (operand_status(bad, bad.blobs) != OperandStatus::invalid) return false;
        }
    }
    for (uint32_t vector = 0; vector <= 1; ++vector) {
        for (uint32_t descriptor = 0; descriptor <= 1; ++descriptor) {
            auto value = captured;
            if (!vector) {
                value.arguments[0].value = 0;
                value.recipe.vector_source_address = value.recipe.vector_present = 0;
                value.recipe.vector_bytes = {};
            }
            if (!descriptor) {
                value.arguments[1].value = 0;
                value.recipe.descriptor_source_address = value.recipe.descriptor_present = 0;
                value.recipe.descriptor_bytes = {};
            }
            decode_operands(encode_operands(value.recipe), value.recipe);
            if (operand_status(value, value.blobs) != OperandStatus::inspect_only) return false;
            value.recipe.vector_present = 2;
            if (operand_status(value, value.blobs) != OperandStatus::invalid) return false;
            value.recipe.vector_present = vector;
            value.recipe.descriptor_present = 2;
            if (operand_status(value, value.blobs) != OperandStatus::invalid) return false;
        }
    }
    auto bad = captured;
    ++bad.recipe.vector_source_address; // Misaligned or inconsistent with original r10.
    if (operand_status(bad, bad.blobs) != OperandStatus::invalid) return false;
    bad = captured;
    ++bad.recipe.descriptor_source_address;
    if (operand_status(bad, bad.blobs) != OperandStatus::invalid) return false;
    bad = captured;
    bad.recipe.vector_present = 0; // An absent association cannot retain an address/ID.
    if (operand_status(bad, bad.blobs) != OperandStatus::invalid) return false;
    bad = captured;
    bad.recipe.descriptor_present = 0;
    return operand_status(bad, bad.blobs) == OperandStatus::invalid;
}
static_assert(operand_validation());
}

static_assert(sizeof(c::ClearPayload)==136 && offsetof(c::ClearPayload,raw_depth_bits)==128);
