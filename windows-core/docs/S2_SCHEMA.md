# S2 field index: packet schema 1, block schema 5

**Guessed / design values, frozen by A1.** Sizes and offsets below are bytes. See `S2_CONTRACT.md` and `S2_TRACE.md` for validation and encoding. Each array is fixed count; variable sections use `Section`.

Schema 5 appends B1 ownership, classification and provenance suffixes below.
All pre-existing member offsets and fully decoded meanings remain unchanged.
All definitions use block schema 5; schemas 1--4 are rejected. Packet schema 1,
ResolveRecipe's 192-byte prefix and S2TRACE framing version 1 remain unchanged.
Nonempty tails start at the current prefix size, never the historical size.

## `Rect` (16 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `int32_t` | `left` |
| 4 | `int32_t` | `top` |
| 8 | `int32_t` | `right` |
| 12 | `int32_t` | `bottom` |

## `Extent` (16 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `uint32_t` | `width` |
| 4 | `uint32_t` | `height` |
| 8 | `uint32_t` | `depth` |
| 12 | `uint32_t` | `samples` |

## `Section` (16 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `uint32_t` | `offset` |
| 4 | `uint32_t` | `count` |
| 8 | `uint32_t` | `stride` |
| 12 | `uint32_t` | `byte_length` |

## `BlockHeader` (32 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `uint64_t` | `id` |
| 8 | `BlockKind` | `kind` |
| 12 | `uint32_t` | `schema` |
| 16 | `uint64_t` | `byte_length` |
| 24 | `uint32_t` | `fixed_bytes` |
| 28 | `uint32_t` | `reserved` |

## `ShaderKey` (24 bytes)

`translator_version` is the current M7 version, 7. Legacy versions 2/3/4/5/6 and
unknown versions are rejected. That compatibility update left layouts and schemas unchanged.

| Offset | Type | Field |
|---:|---|---|
| 0 | `uint64_t` | `hash` |
| 8 | `ShaderStage` | `stage` |
| 12 | `uint32_t` | `options` |
| 16 | `uint32_t` | `translator_version` |
| 20 | `uint32_t` | `reserved` |

## `ByteBlob` (56 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `uint64_t` | `content_hash` |
| 40 | `Section` | `bytes` |

## `Allocation` (80 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `uint64_t` | `generation` |
| 40 | `uint64_t` | `byte_length` |
| 48 | `AllocationId` | `backing` |
| 56 | `uint64_t` | `backing_offset` |
| 64 | `StorageKind` | `storage` |
| 68 | `uint32_t` | `reserved` |
| 72 | `ProvenanceId` | `provenance` |

## `Resource` (56 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `AllocationId` | `allocation` |
| 40 | `ResourceKind` | `kind` |
| 44 | `uint32_t` | `reserved` |
| 48 | `ProvenanceId` | `provenance` |

## `ResourceVersion` (120 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `ResourceId` | `resource` |
| 40 | `uint64_t` | `version` |
| 48 | `ResourceVersionId` | `previous` |
| 56 | `ByteBlobId` | `bytes` |
| 64 | `uint64_t` | `byte_offset` |
| 72 | `uint64_t` | `byte_length` |
| 80 | `uint64_t` | `producer_sequence` |
| 88 | `ContentOrigin` | `origin` |
| 92 | `uint32_t` | `reserved` |
| 96 | `ProvenanceId` | `writer` |
| 104 | `Section` | `initialized_ranges` |


## `ShaderProgram` (80 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `ShaderKey` | `key` |
| 56 | `ByteBlobId` | `container` |
| 64 | `ByteBlobId` | `reflection` |
| 72 | `ByteBlobId` | `defaults` |

## `Declaration` (56 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `uint32_t` | `element_count` |
| 36 | `uint32_t` | `element_stride` |
| 40 | `ByteBlobId` | `elements` |
| 48 | `ProvenanceId` | `provenance` |

## `RawState` (16 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `uint32_t` | `device_offset` |
| 4 | `uint32_t` | `width` |
| 8 | `uint64_t` | `value` |

## `StateValue` (16 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `StateField` | `field` |
| 4 | `uint32_t` | `index` |
| 8 | `uint64_t` | `value` |

StateField appends (no existing key or layout changes): 45
`two_sided_stencil_enable` (0/1), 46 `back_stencil_reference`,
47 `back_stencil_read_mask`, 48 `back_stencil_write_mask` (0..255).
All use index=0; original byte mapping and enabled-state requirements are
in S2_CONTRACT's B1 Resume 2 stencil section.

## `StateBlock` (144 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `ShaderProgramId` | `vertex_program` |
| 40 | `ShaderProgramId` | `pixel_program` |
| 48 | `DeclarationId` | `declaration` |
| 56 | `uint32_t` | `topology_class` |
| 60 | `uint32_t` | `scissor_enable` |
| 64 | `uint32_t[6]` | `viewport_words` |
| 88 | `Rect` | `scissor` |
| 104 | `Section` | `raw_states` |
| 120 | `Section` | `values` |
| 136 | `uint32_t` | `unclassified` |
| 140 | `uint32_t` | `classification_reserved` |


## `TextureBinding` (64 bytes)

`slot` is the physical Xenos fetch slot 0..31 in either stage; VS slots 16+
remain physical here. Host descriptor indices are materialized separately.

| Offset | Type | Field |
|---:|---|---|
| 0 | `ShaderStage` | `stage` |
| 4 | `uint32_t` | `slot` |
| 8 | `ResourceVersionId` | `version` |
| 16 | `TextureViewId` | `view` |
| 24 | `SamplerId` | `sampler` |
| 32 | `uint32_t[6]` | `fetch_words` |
| 56 | `uint32_t[2]` | `reserved` |

## `BindingBlock` (48 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `Section` | `textures` |

## `ConstantRange` (48 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `ShaderStage` | `stage` |
| 4 | `ConstantKind` | `kind` |
| 8 | `uint32_t` | `first_slot` |
| 12 | `uint32_t` | `slot_count` |
| 16 | `ByteBlobId` | `bytes` |
| 24 | `uint64_t` | `byte_offset` |
| 32 | `uint64_t` | `byte_length` |
| 40 | `ProvenanceId` | `provenance` |

## `ConstantBlock` (64 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `Section` | `ranges` |
| 48 | `Section` | `raw_writes` |


## `VertexFetch` (56 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `uint32_t` | `instruction` |
| 4 | `uint32_t` | `slot` |
| 8 | `ResourceVersionId` | `version` |
| 16 | `uint64_t` | `byte_offset` |
| 24 | `uint64_t` | `byte_length` |
| 32 | `uint32_t` | `stride` |
| 36 | `uint32_t` | `endian` |
| 40 | `uint32_t[2]` | `fetch_words` |
| 48 | `uint32_t` | `declaration_element` |
| 52 | `uint32_t` | `reserved` |

## `VertexSet` (72 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `DeclarationId` | `declaration` |
| 40 | `Section` | `fetches` |
| 56 | `uint32_t` | `up_source_address` |
| 60 | `uint32_t` | `up_stride` |
| 64 | `ByteBlobId` | `up_bytes` |


## `IndexBinding` (64 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `ResourceVersionId` | `version` |
| 40 | `uint64_t` | `byte_offset` |
| 48 | `uint64_t` | `byte_length` |
| 56 | `uint32_t` | `index_bytes` |
| 60 | `uint32_t` | `endian` |

## `TargetBinding` (32 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `uint32_t` | `slot` |
| 4 | `uint32_t` | `aspects` |
| 8 | `ResourceVersionId` | `before` |
| 16 | `ResourceVersionId` | `after` |
| 24 | `SurfaceViewId` | `view` |

## `TargetSet` (48 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `Section` | `targets` |

## `ProvenanceRange` (48 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `AllocationId` | `allocation` |
| 8 | `uint32_t` | `source_guest_address` |
| 12 | `uint32_t` | `producer_pc` |
| 16 | `uint64_t` | `byte_length` |
| 24 | `uint32_t` | `caller_lr` |
| 28 | `ShaderStage` | `stage` |
| 32 | `uint32_t` | `constant_kind` |
| 36 | `uint32_t` | `first_slot` |
| 40 | `uint32_t` | `slot_count` |
| 44 | `uint32_t` | `flags` |

## `Provenance` (48 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `Section` | `ranges` |

## `MipLayout` (48 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `uint32_t` | `mip` |
| 4 | `uint32_t` | `layer` |
| 8 | `uint64_t` | `base_offset` |
| 16 | `uint64_t` | `byte_length` |
| 24 | `uint32_t` | `width` |
| 28 | `uint32_t` | `height` |
| 32 | `uint32_t` | `depth` |
| 36 | `uint32_t` | `row_pitch` |
| 40 | `uint32_t` | `slice_pitch` |
| 44 | `uint32_t` | `flags` |

B1 Resume 4 appends the original view-header associations below. SurfaceView
has a current 128-byte prefix, TextureView 248; its nonempty mips tail starts at 248.
Every existing member offset and meaning is retained. Current block schema is 5;
packet/trace versions stay 1. Surface blobs contain exactly 40 bytes, texture
blobs 52. Presence/address/blob and capture rules are in S2_CONTRACT.

## `TextureView` (248 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `ResourceVersionId` | `base_version` |
| 40 | `ResourceVersionId` | `mip_version` |
| 48 | `uint64_t` | `base_offset` |
| 56 | `uint64_t` | `mip_offset` |
| 64 | `uint32_t[6]` | `fetch_words` |
| 88 | `uint32_t` | `width` |
| 92 | `uint32_t` | `height` |
| 96 | `uint32_t` | `depth` |
| 100 | `uint32_t` | `pitch` |
| 104 | `uint32_t` | `format` |
| 108 | `uint32_t` | `endian` |
| 112 | `uint32_t` | `tiled` |
| 116 | `uint32_t` | `swizzle` |
| 120 | `uint32_t` | `sign` |
| 124 | `uint32_t` | `gamma` |
| 128 | `uint32_t` | `dimension` |
| 132 | `uint32_t` | `first_mip` |
| 136 | `uint32_t` | `mip_count` |
| 140 | `uint32_t` | `layer_count` |
| 144 | `uint32_t` | `packed_tail` |
| 148 | `uint32_t` | `reserved` |
| 152 | `Section` | `mips` |
| 168 | `uint32_t` | `header_source_address` |
| 172 | `uint32_t` | `header_present` |
| 176 | `ByteBlobId` | `header_bytes` |
| 184 | `uint32_t` | `unclassified` |
| 188 | `uint32_t` | `classification_reserved` |
| 192 | `uint32_t` | `fetch_source_address` |
| 196 | `uint32_t` | `fetch_present` |
| 200 | `ByteBlobId` | `fetch_bytes` |
| 208 | `uint32_t` | `numeric_integer` |
| 212 | `int32_t` | `exponent_adjust` |
| 216 | `uint32_t` | `base_source_address` |
| 220 | `uint32_t` | `base_present` |
| 224 | `ResourceVersionId` | `base_capture` |
| 232 | `uint32_t` | `mip_source_address` |
| 236 | `uint32_t` | `mip_present` |
| 240 | `ResourceVersionId` | `mip_capture` |


## `Sampler` (104 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `uint32_t[6]` | `fetch_words` |
| 56 | `uint32_t` | `min_filter` |
| 60 | `uint32_t` | `mag_filter` |
| 64 | `uint32_t` | `mip_filter` |
| 68 | `uint32_t` | `address_u` |
| 72 | `uint32_t` | `address_v` |
| 76 | `uint32_t` | `address_w` |
| 80 | `uint32_t` | `anisotropy` |
| 84 | `uint32_t` | `border_color` |
| 88 | `uint32_t` | `min_lod_bits` |
| 92 | `uint32_t` | `max_lod_bits` |
| 96 | `uint32_t` | `lod_bias_bits` |
| 100 | `uint32_t` | `reserved` |

## `SurfaceView` (128 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `AllocationId` | `storage` |
| 40 | `uint64_t` | `byte_offset` |
| 48 | `uint64_t` | `byte_length` |
| 56 | `Extent` | `extent` |
| 72 | `uint32_t` | `pitch` |
| 76 | `uint32_t` | `format` |
| 80 | `uint32_t` | `aspects` |
| 84 | `uint32_t` | `reserved` |
| 88 | `uint32_t` | `header_source_address` |
| 92 | `uint32_t` | `header_present` |
| 96 | `ByteBlobId` | `header_bytes` |
| 104 | `uint32_t` | `unclassified` |
| 108 | `uint32_t` | `classification_reserved` |
| 112 | `uint32_t` | `header_tail_source_address` |
| 116 | `uint32_t` | `header_tail_present` |
| 120 | `ByteBlobId` | `header_tail_bytes` |


## `ClearPayload` (136 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `TargetSetId` | `targets` |
| 40 | `Section` | `rectangles` |
| 56 | `uint32_t` | `flags` |
| 60 | `uint32_t` | `color` |
| 64 | `uint32_t` | `depth_bits` |
| 68 | `uint32_t` | `stencil` |
| 72 | `ProvenanceId` | `provenance` |
| 80 | `uint32_t[6]` | `viewport_words` |
| 104 | `Rect` | `scissor` |
| 120 | `uint32_t` | `scissor_enable` |
| 124 | `uint32_t` | `raster_rectangle_mode` |
| 128 | `uint64_t` | `raw_depth_bits` |

## `ResolveRecipe` (192 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `ResourceVersionId` | `source` |
| 40 | `ResourceVersionId` | `destination_before` |
| 48 | `ResourceVersionId` | `destination_after` |
| 56 | `SurfaceViewId` | `source_view` |
| 64 | `TextureViewId` | `destination_view` |
| 72 | `Rect` | `source_rect` |
| 88 | `int32_t` | `destination_x` |
| 92 | `int32_t` | `destination_y` |
| 96 | `uint32_t` | `flags` |
| 100 | `uint32_t` | `source_slot` |
| 104 | `uint32_t` | `mip` |
| 108 | `uint32_t` | `layer` |
| 112 | `uint32_t` | `sample_mode` |
| 116 | `uint32_t` | `aspects` |
| 120 | `uint32_t` | `clear_flags` |
| 124 | `uint32_t` | `clear_color` |
| 128 | `uint32_t` | `clear_depth_bits` |
| 132 | `uint32_t` | `clear_stencil` |
| 136 | `uint32_t` | `verified` |
| 140 | `uint32_t` | `reserved` |
| 144 | `Section` | `raw_arguments` |
| 160 | `uint32_t` | `vector_source_address` |
| 164 | `uint32_t` | `vector_present` |
| 168 | `ByteBlobId` | `vector_bytes` |
| 176 | `uint32_t` | `descriptor_source_address` |
| 180 | `uint32_t` | `descriptor_present` |
| 184 | `ByteBlobId` | `descriptor_bytes` |

## `RawArgument` (16 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `uint32_t` | `location` |
| 4 | `uint32_t` | `reserved` |
| 8 | `uint64_t` | `value` |

## `FrameInfo` (136 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `uint64_t` | `extent_epoch` |
| 40 | `Extent` | `guest` |
| 56 | `Extent` | `internal` |
| 72 | `Extent` | `window` |
| 88 | `uint32_t` | `timing_policy` |
| 92 | `uint32_t` | `simulation_rate_num` |
| 96 | `uint32_t` | `simulation_rate_den` |
| 100 | `uint32_t` | `presentation_rate_num` |
| 104 | `uint32_t` | `presentation_rate_den` |
| 108 | `uint32_t` | `color_space` |
| 112 | `uint32_t` | `pixel_format` |
| 116 | `uint32_t` | `reserved` |
| 120 | `Section` | `callbacks` |


## `UploadRecipe` (88 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `ResourceVersionId` | `destination` |
| 40 | `ByteBlobId` | `bytes` |
| 48 | `uint64_t` | `source_offset` |
| 56 | `uint64_t` | `destination_offset` |
| 64 | `uint64_t` | `byte_length` |
| 72 | `TextureViewId` | `texture_view` |
| 80 | `uint32_t` | `mip` |
| 84 | `uint32_t` | `layer` |

## `ReadbackRecipe` (72 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `BlockHeader` | `header` |
| 32 | `ResourceVersionId` | `source` |
| 40 | `uint64_t` | `byte_offset` |
| 48 | `uint64_t` | `byte_length` |
| 56 | `TextureViewId` | `texture_view` |
| 64 | `uint32_t` | `mip` |
| 68 | `uint32_t` | `layer` |

## `PacketHeader` (32 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `uint64_t` | `logical_frame_id` |
| 8 | `uint64_t` | `sequence` |
| 16 | `PacketKind` | `kind` |
| 20 | `uint32_t` | `flags` |
| 24 | `uint32_t` | `guest_pc` |
| 28 | `uint32_t` | `guest_lr` |

## `DrawPacket` (128 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `PacketHeader` | `header` |
| 32 | `StateId` | `state_id` |
| 40 | `BindingId` | `bindings_id` |
| 48 | `ConstantId` | `constants_id` |
| 56 | `VertexSetId` | `vertex_set_id` |
| 64 | `IndexBindingId` | `index_binding_id` |
| 72 | `TargetSetId` | `target_set_id` |
| 80 | `uint32_t` | `primitive` |
| 84 | `uint32_t` | `vertex_count` |
| 88 | `uint32_t` | `index_count` |
| 92 | `uint32_t` | `first_vertex` |
| 96 | `uint32_t` | `first_index` |
| 100 | `int32_t` | `base_vertex` |
| 104 | `uint32_t` | `instance_count` |
| 108 | `uint32_t` | `restart_mode` |
| 112 | `ProvenanceId` | `provenance_id` |
| 120 | `CaptureBatchId` | `capture_batch_id` |

## `ClearPacket` (128 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `PacketHeader` | `header` |
| 32 | `TargetSetId` | `target_set_id` |
| 40 | `ClearPayloadId` | `payload_id` |
| 48 | `ProvenanceId` | `provenance_id` |
| 56 | `CaptureBatchId` | `capture_batch_id` |
| 64 | `uint64_t[8]` | `reserved` |

## `ResolvePacket` (128 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `PacketHeader` | `header` |
| 32 | `ResolveRecipeId` | `recipe_id` |
| 40 | `CompletionTicketId` | `ticket_id` |
| 48 | `ProvenanceId` | `provenance_id` |
| 56 | `CaptureBatchId` | `capture_batch_id` |
| 64 | `uint64_t[8]` | `reserved` |

## `EndFramePacket` (128 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `PacketHeader` | `header` |
| 32 | `FrameInfoId` | `frame_info_id` |
| 40 | `ResourceVersionId` | `final_image` |
| 48 | `ProvenanceId` | `provenance_id` |
| 56 | `CaptureBatchId` | `capture_batch_id` |
| 64 | `uint64_t[8]` | `reserved` |

## `UploadPacket` (128 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `PacketHeader` | `header` |
| 32 | `ResourceVersionId` | `version_id` |
| 40 | `UploadRecipeId` | `recipe_id` |
| 48 | `ByteBlobId` | `bytes_id` |
| 56 | `CaptureBatchId` | `capture_batch_id` |
| 64 | `uint64_t[8]` | `reserved` |

## `ReadbackPacket` (128 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `PacketHeader` | `header` |
| 32 | `CompletionTicketId` | `ticket_id` |
| 40 | `ReadbackRecipeId` | `recipe_id` |
| 48 | `ProvenanceId` | `provenance_id` |
| 56 | `CaptureBatchId` | `capture_batch_id` |
| 64 | `uint64_t[8]` | `reserved` |

## `ReleasePacket` (128 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `PacketHeader` | `header` |
| 32 | `uint64_t` | `released_id` |
| 40 | `BlockKind` | `released_kind` |
| 44 | `uint32_t` | `reserved_word` |
| 48 | `uint64_t` | `last_use_sequence` |
| 56 | `CaptureBatchId` | `capture_batch_id` |
| 64 | `uint64_t[8]` | `reserved` |

## `CompletionTicket` (96 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `CompletionTicketId` | `id` |
| 8 | `ResourceVersionId` | `version` |
| 16 | `uint64_t` | `producer_dependency` |
| 24 | `uint64_t` | `published_cutoff` |
| 32 | `AllocationId` | `allocation` |
| 40 | `uint64_t` | `byte_offset` |
| 48 | `uint64_t` | `byte_length` |
| 56 | `ByteBlobId` | `control_payload` |
| 64 | `CompletionKind` | `kind` |
| 68 | `uint32_t` | `callback_type` |
| 72 | `uint32_t` | `callback_pc` |
| 76 | `uint32_t` | `callback_context` |
| 80 | `ProvenanceId` | `provenance` |
| 88 | `CaptureBatchId` | `capture_batch_id` |

## `CompletionResult` (32 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `CompletionTicketId` | `id` |
| 8 | `ByteBlobId` | `bytes` |
| 16 | `uint64_t` | `fence_value` |
| 24 | `CompletionStatus` | `status` |
| 28 | `uint32_t` | `error_code` |

## `TraceHeader` (256 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `uint8_t[8]` | `magic` |
| 8 | `uint32_t` | `version` |
| 12 | `uint32_t` | `header_bytes` |
| 16 | `uint32_t` | `packet_schema` |
| 20 | `uint32_t` | `block_schema` |
| 24 | `uint32_t` | `flags` |
| 28 | `uint32_t` | `shader_options_mask` |
| 32 | `uint8_t[32]` | `xex_sha256` |
| 64 | `uint8_t[32]` | `source_sha256` |
| 96 | `uint8_t[32]` | `m14_sha256` |
| 128 | `uint32_t` | `translator_version` |
| 132 | `uint32_t` | `timing_policy` |
| 136 | `uint64_t` | `compiler_fingerprint` |
| 144 | `uint64_t` | `cache_fingerprint` |
| 152 | `uint32_t` | `guest_width` |
| 156 | `uint32_t` | `guest_height` |
| 160 | `uint32_t` | `internal_width` |
| 164 | `uint32_t` | `internal_height` |
| 168 | `uint32_t` | `window_width` |
| 172 | `uint32_t` | `window_height` |
| 176 | `uint32_t` | `simulation_rate_num` |
| 180 | `uint32_t` | `simulation_rate_den` |
| 184 | `uint32_t` | `presentation_rate_num` |
| 188 | `uint32_t` | `presentation_rate_den` |
| 192 | `uint8_t[32]` | `route_sha256` |
| 224 | `uint64_t` | `input_seed` |
| 232 | `uint64_t` | `record_count` |
| 240 | `uint64_t` | `reserved` |
| 248 | `uint64_t` | `checksum` |

## `TraceRecordHeader` (48 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `TraceRecordKind` | `kind` |
| 4 | `uint32_t` | `flags` |
| 8 | `uint64_t` | `payload_bytes` |
| 16 | `uint64_t` | `logical_frame_id` |
| 24 | `uint64_t` | `sequence` |
| 32 | `uint64_t` | `ordinal` |
| 40 | `uint64_t` | `checksum` |

## `TraceFrameEnd` (112 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `uint64_t` | `logical_frame_id` |
| 8 | `uint64_t` | `first_sequence` |
| 16 | `uint64_t` | `last_sequence` |
| 24 | `uint64_t` | `packet_count` |
| 32 | `uint64_t` | `definition_count` |
| 40 | `uint64_t` | `snapshot_bytes` |
| 48 | `uint64_t` | `draw_count` |
| 56 | `uint64_t` | `clear_count` |
| 64 | `uint64_t` | `resolve_count` |
| 72 | `uint64_t` | `upload_count` |
| 80 | `uint64_t` | `readback_count` |
| 88 | `uint64_t` | `release_count` |
| 96 | `uint64_t` | `checksum` |
| 104 | `uint32_t` | `flags` |
| 108 | `uint32_t` | `reserved` |

## `TraceFooter` (48 bytes)

| Offset | Type | Field |
|---:|---|---|
| 0 | `uint64_t` | `record_count` |
| 8 | `uint64_t` | `frame_count` |
| 16 | `uint64_t` | `packet_count` |
| 24 | `uint64_t` | `definition_count` |
| 32 | `uint64_t` | `checksum` |
| 40 | `uint32_t` | `flags` |
| 44 | `uint32_t` | `reserved` |

## B1 Resume 5 native/wire boundary (block schema 5)

ByteBlob.content_hash is zero in every production/cost in-memory definition and
D lease. Native consumers do not compute or validate it. The diagnostic serializer
computes xxHash64(raw owned section bytes, seed 0) in its wire copy, including
empty blobs. The shared wire reader still requires and validates that hash. All
other diagnostic-only hashes, checksums and oracle fields follow the same rule.

Block schema 4 appends ClearPayload.raw_depth_bits:u64 at offset 128; fixed
prefix size is 136, rectangles start at 136. It preserves the original f1
binary64 operand (`private/raw/ppc_recomp.51.cpp:30402`); existing depth_bits
remains the binary32 effective operand at offset 64. All previous member offsets
are unchanged. This was the schema-4 revision; current B1 definitions use
schema 5 and schemas 1--4 are rejected.
Packet schema and S2TRACE framing remain 1.

## B1 section entries

`InitializedRange` (16 bytes): u64 byte_offset@0, u64 byte_length@8.
`RawConstantWrite` (32 bytes): u32 guest_pc@0, source_address@4,
register_base@8, unit_bytes@12; u64 mask@16; ByteBlobId bytes@24.
`CallbackOperand` (32 bytes): u32 type@0, routine@4, argument@8,
guest_pc@12, guest_lr@16, reserved@20; u64 published_cutoff@24.
Each is standard-layout/trivially-copyable, with every member asserted in blocks.h.
StorageKind and ContentOrigin each append unclassified=5; existing values stay fixed.
