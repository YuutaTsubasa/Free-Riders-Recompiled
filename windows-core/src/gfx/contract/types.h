// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// S2 packet schema 1, block schema 5: design values, not native-memory wire serialization.
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace core::gfx::contract {
inline constexpr uint32_t packet_schema = 1, block_schema = 5;
template<class Tag> struct Id { uint64_t value; };
struct AllocationTag;
using AllocationId = Id<AllocationTag>;
static_assert(sizeof(AllocationId) == 8 && offsetof(AllocationId, value) == 0);
static_assert(std::is_standard_layout_v<AllocationId> && std::is_trivially_copyable_v<AllocationId>);
struct ResourceTag;
using ResourceId = Id<ResourceTag>;
static_assert(sizeof(ResourceId) == 8 && offsetof(ResourceId, value) == 0);
static_assert(std::is_standard_layout_v<ResourceId> && std::is_trivially_copyable_v<ResourceId>);
struct ResourceVersionTag;
using ResourceVersionId = Id<ResourceVersionTag>;
static_assert(sizeof(ResourceVersionId) == 8 && offsetof(ResourceVersionId, value) == 0);
static_assert(std::is_standard_layout_v<ResourceVersionId> && std::is_trivially_copyable_v<ResourceVersionId>);
struct ByteBlobTag;
using ByteBlobId = Id<ByteBlobTag>;
static_assert(sizeof(ByteBlobId) == 8 && offsetof(ByteBlobId, value) == 0);
static_assert(std::is_standard_layout_v<ByteBlobId> && std::is_trivially_copyable_v<ByteBlobId>);
struct ShaderProgramTag;
using ShaderProgramId = Id<ShaderProgramTag>;
static_assert(sizeof(ShaderProgramId) == 8 && offsetof(ShaderProgramId, value) == 0);
static_assert(std::is_standard_layout_v<ShaderProgramId> && std::is_trivially_copyable_v<ShaderProgramId>);
struct DeclarationTag;
using DeclarationId = Id<DeclarationTag>;
static_assert(sizeof(DeclarationId) == 8 && offsetof(DeclarationId, value) == 0);
static_assert(std::is_standard_layout_v<DeclarationId> && std::is_trivially_copyable_v<DeclarationId>);
struct StateTag;
using StateId = Id<StateTag>;
static_assert(sizeof(StateId) == 8 && offsetof(StateId, value) == 0);
static_assert(std::is_standard_layout_v<StateId> && std::is_trivially_copyable_v<StateId>);
struct BindingTag;
using BindingId = Id<BindingTag>;
static_assert(sizeof(BindingId) == 8 && offsetof(BindingId, value) == 0);
static_assert(std::is_standard_layout_v<BindingId> && std::is_trivially_copyable_v<BindingId>);
struct ConstantTag;
using ConstantId = Id<ConstantTag>;
static_assert(sizeof(ConstantId) == 8 && offsetof(ConstantId, value) == 0);
static_assert(std::is_standard_layout_v<ConstantId> && std::is_trivially_copyable_v<ConstantId>);
struct VertexSetTag;
using VertexSetId = Id<VertexSetTag>;
static_assert(sizeof(VertexSetId) == 8 && offsetof(VertexSetId, value) == 0);
static_assert(std::is_standard_layout_v<VertexSetId> && std::is_trivially_copyable_v<VertexSetId>);
struct IndexBindingTag;
using IndexBindingId = Id<IndexBindingTag>;
static_assert(sizeof(IndexBindingId) == 8 && offsetof(IndexBindingId, value) == 0);
static_assert(std::is_standard_layout_v<IndexBindingId> && std::is_trivially_copyable_v<IndexBindingId>);
struct TargetSetTag;
using TargetSetId = Id<TargetSetTag>;
static_assert(sizeof(TargetSetId) == 8 && offsetof(TargetSetId, value) == 0);
static_assert(std::is_standard_layout_v<TargetSetId> && std::is_trivially_copyable_v<TargetSetId>);
struct ProvenanceTag;
using ProvenanceId = Id<ProvenanceTag>;
static_assert(sizeof(ProvenanceId) == 8 && offsetof(ProvenanceId, value) == 0);
static_assert(std::is_standard_layout_v<ProvenanceId> && std::is_trivially_copyable_v<ProvenanceId>);
struct TextureViewTag;
using TextureViewId = Id<TextureViewTag>;
static_assert(sizeof(TextureViewId) == 8 && offsetof(TextureViewId, value) == 0);
static_assert(std::is_standard_layout_v<TextureViewId> && std::is_trivially_copyable_v<TextureViewId>);
struct SamplerTag;
using SamplerId = Id<SamplerTag>;
static_assert(sizeof(SamplerId) == 8 && offsetof(SamplerId, value) == 0);
static_assert(std::is_standard_layout_v<SamplerId> && std::is_trivially_copyable_v<SamplerId>);
struct SurfaceViewTag;
using SurfaceViewId = Id<SurfaceViewTag>;
static_assert(sizeof(SurfaceViewId) == 8 && offsetof(SurfaceViewId, value) == 0);
static_assert(std::is_standard_layout_v<SurfaceViewId> && std::is_trivially_copyable_v<SurfaceViewId>);
struct ClearPayloadTag;
using ClearPayloadId = Id<ClearPayloadTag>;
static_assert(sizeof(ClearPayloadId) == 8 && offsetof(ClearPayloadId, value) == 0);
static_assert(std::is_standard_layout_v<ClearPayloadId> && std::is_trivially_copyable_v<ClearPayloadId>);
struct ResolveRecipeTag;
using ResolveRecipeId = Id<ResolveRecipeTag>;
static_assert(sizeof(ResolveRecipeId) == 8 && offsetof(ResolveRecipeId, value) == 0);
static_assert(std::is_standard_layout_v<ResolveRecipeId> && std::is_trivially_copyable_v<ResolveRecipeId>);
struct FrameInfoTag;
using FrameInfoId = Id<FrameInfoTag>;
static_assert(sizeof(FrameInfoId) == 8 && offsetof(FrameInfoId, value) == 0);
static_assert(std::is_standard_layout_v<FrameInfoId> && std::is_trivially_copyable_v<FrameInfoId>);
struct UploadRecipeTag;
using UploadRecipeId = Id<UploadRecipeTag>;
static_assert(sizeof(UploadRecipeId) == 8 && offsetof(UploadRecipeId, value) == 0);
static_assert(std::is_standard_layout_v<UploadRecipeId> && std::is_trivially_copyable_v<UploadRecipeId>);
struct ReadbackRecipeTag;
using ReadbackRecipeId = Id<ReadbackRecipeTag>;
static_assert(sizeof(ReadbackRecipeId) == 8 && offsetof(ReadbackRecipeId, value) == 0);
static_assert(std::is_standard_layout_v<ReadbackRecipeId> && std::is_trivially_copyable_v<ReadbackRecipeId>);
struct CompletionTicketTag;
using CompletionTicketId = Id<CompletionTicketTag>;
static_assert(sizeof(CompletionTicketId) == 8 && offsetof(CompletionTicketId, value) == 0);
static_assert(std::is_standard_layout_v<CompletionTicketId> && std::is_trivially_copyable_v<CompletionTicketId>);
struct CaptureBatchTag;
using CaptureBatchId = Id<CaptureBatchTag>;
static_assert(sizeof(CaptureBatchId) == 8 && offsetof(CaptureBatchId, value) == 0);
static_assert(std::is_standard_layout_v<CaptureBatchId> && std::is_trivially_copyable_v<CaptureBatchId>);
enum class PacketKind : uint32_t {
    draw = 1,
    clear = 2,
    resolve = 3,
    end_frame = 4,
    upload = 5,
    readback = 6,
    release = 7,
};
static_assert(sizeof(PacketKind) == 4);
enum class BlockKind : uint32_t {
    byte_blob = 1,
    allocation = 2,
    resource = 3,
    resource_version = 4,
    shader_program = 5,
    declaration = 6,
    state = 7,
    binding = 8,
    constant = 9,
    vertex_set = 10,
    index_binding = 11,
    target_set = 12,
    provenance = 13,
    texture_view = 14,
    sampler = 15,
    surface_view = 16,
    clear_payload = 17,
    resolve_recipe = 18,
    frame_info = 19,
    upload_recipe = 20,
    readback_recipe = 21,
};
static_assert(sizeof(BlockKind) == 4);
enum class ShaderStage : uint32_t {
    vertex = 0,
    pixel = 1,
};
static_assert(sizeof(ShaderStage) == 4);
enum class ConstantKind : uint32_t {
    float4 = 1,
    packed_loop = 2,
    boolean_bits = 3,
};
static_assert(sizeof(ConstantKind) == 4);
enum class StorageKind : uint32_t {
    guest_view = 1,
    verified_alias = 2,
    edram = 3,
    host_default = 4,
    unclassified = 5, // Bounded logical identity; no executable storage/lifetime claim.
};
static_assert(sizeof(StorageKind) == 4);
enum class ResourceKind : uint32_t {
    vertex_buffer = 1,
    index_buffer = 2,
    texture = 3,
    color_surface = 4,
    depth_surface = 5,
    immediate = 6,
};
static_assert(sizeof(ResourceKind) == 4);
enum class ContentOrigin : uint32_t {
    cpu_snapshot = 1,
    cpu_patch = 2,
    gpu_write = 3,
    gpu_resolve = 4,
    unclassified = 5, // Unknown/incomplete bytes, no producer; inspectable missing content evidence.
};
static_assert(sizeof(ContentOrigin) == 4);
enum class StateField : uint32_t {
    blend_enable = 1,
    blend_source = 2,
    blend_destination = 3,
    blend_operation = 4,
    blend_source_alpha = 5,
    blend_destination_alpha = 6,
    blend_operation_alpha = 7,
    color_write_mask = 8,
    depth_enable = 9,
    depth_write = 10,
    depth_compare = 11,
    stencil_enable = 12,
    stencil_compare = 13,
    stencil_fail = 14,
    stencil_depth_fail = 15,
    stencil_pass = 16,
    stencil_reference = 17,
    stencil_read_mask = 18,
    stencil_write_mask = 19,
    back_stencil_compare = 20,
    back_stencil_fail = 21,
    back_stencil_depth_fail = 22,
    back_stencil_pass = 23,
    cull_mode = 24,
    fill_mode = 25,
    front_face = 26,
    depth_bias = 27,
    slope_depth_bias = 28,
    depth_bias_clamp = 29,
    sample_count = 30,
    sample_mask = 31,
    alpha_to_coverage = 32,
    alpha_test_enable = 33,
    alpha_compare = 34,
    alpha_reference = 35,
    viewport_transform = 36,
    primitive_restart = 37,
    restart_index = 38,
    clip_enable = 39,
    clip_plane = 40,
    half_pixel_x = 41,
    half_pixel_y = 42,
    blend_constant = 43,
    depth_clip = 44,
    two_sided_stencil_enable = 45,
    back_stencil_reference = 46,
    back_stencil_read_mask = 47,
    back_stencil_write_mask = 48,
};
static_assert(sizeof(StateField) == 4);
static_assert(uint32_t(StateField::depth_clip) == 44);
static_assert(uint32_t(StateField::two_sided_stencil_enable) == 45);
static_assert(uint32_t(StateField::back_stencil_reference) == 46);
static_assert(uint32_t(StateField::back_stencil_read_mask) == 47);
static_assert(uint32_t(StateField::back_stencil_write_mask) == 48);
inline constexpr uint32_t shader_options_mask = 7, raw_fetch_option = 1, normal_option = 2, alpha_option = 4;
inline constexpr uint32_t draw_indexed = 1, draw_up = 2, draw_flags_mask = 3;
struct Rect {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
};
static_assert(sizeof(Rect) == 16);
static_assert(std::is_standard_layout_v<Rect> && std::is_trivially_copyable_v<Rect>);
static_assert(offsetof(Rect, left) == 0);
static_assert(offsetof(Rect, top) == 4);
static_assert(offsetof(Rect, right) == 8);
static_assert(offsetof(Rect, bottom) == 12);
struct Extent {
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t samples;
};
static_assert(sizeof(Extent) == 16);
static_assert(std::is_standard_layout_v<Extent> && std::is_trivially_copyable_v<Extent>);
static_assert(offsetof(Extent, width) == 0);
static_assert(offsetof(Extent, height) == 4);
static_assert(offsetof(Extent, depth) == 8);
static_assert(offsetof(Extent, samples) == 12);
struct Section {
    uint32_t offset;
    uint32_t count;
    uint32_t stride;
    uint32_t byte_length;
};
static_assert(sizeof(Section) == 16);
static_assert(std::is_standard_layout_v<Section> && std::is_trivially_copyable_v<Section>);
static_assert(offsetof(Section, offset) == 0);
static_assert(offsetof(Section, count) == 4);
static_assert(offsetof(Section, stride) == 8);
static_assert(offsetof(Section, byte_length) == 12);
struct BlockHeader {
    uint64_t id;
    BlockKind kind;
    uint32_t schema;
    uint64_t byte_length;
    uint32_t fixed_bytes;
    uint32_t reserved;
};
static_assert(sizeof(BlockHeader) == 32);
static_assert(std::is_standard_layout_v<BlockHeader> && std::is_trivially_copyable_v<BlockHeader>);
static_assert(offsetof(BlockHeader, id) == 0);
static_assert(offsetof(BlockHeader, kind) == 8);
static_assert(offsetof(BlockHeader, schema) == 12);
static_assert(offsetof(BlockHeader, byte_length) == 16);
static_assert(offsetof(BlockHeader, fixed_bytes) == 24);
static_assert(offsetof(BlockHeader, reserved) == 28);
struct ShaderKey {
    uint64_t hash;
    ShaderStage stage;
    uint32_t options;
    uint32_t translator_version;
    uint32_t reserved;
};
static_assert(sizeof(ShaderKey) == 24);
static_assert(std::is_standard_layout_v<ShaderKey> && std::is_trivially_copyable_v<ShaderKey>);
static_assert(offsetof(ShaderKey, hash) == 0);
static_assert(offsetof(ShaderKey, stage) == 8);
static_assert(offsetof(ShaderKey, options) == 12);
static_assert(offsetof(ShaderKey, translator_version) == 16);
static_assert(offsetof(ShaderKey, reserved) == 20);
}
