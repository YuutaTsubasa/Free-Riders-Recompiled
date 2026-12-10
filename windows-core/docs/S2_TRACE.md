# S2TRACE v1

**Guessed / design values, frozen by A1.** This is a diagnostic, portable wire format for packages B and I. Its normative field index is [S2_SCHEMA.md](S2_SCHEMA.md), with numeric enums in `src/gfx/contract/types.h` and `trace.h`. Ownership, required references and ranges follow [S2_CONTRACT.md](S2_CONTRACT.md). No runtime trace writer or reader is installed by A1.

## Primitive encoding and bounds

All u32/u64 fields are explicitly little-endian; i32 uses two's complement. Float values are IEEE-754 bit patterns in their named integer fields. Arrays encode each element in order. There is no native-struct dump, host pointer, host GPU address, descriptor heap index or serialized C++ padding. Guest addresses appear only as diagnostic provenance, PC/LR, explicit original RawArguments or callback labels and must never be dereferenced by replay. ByteBlob data preserves its declared content byte order (guest payload remains raw, often big-endian).

Checksums and content hashes use **xxHash64, seed 0**, the algorithm already vendored under `thirdparty/XenonRecomp/thirdparty/xxHash`. Encode the numeric u64 digest little-endian, not the library's network-order canonical-hash representation. Hash only the specified encoded bytes. Fingerprints named SHA-256 are 32 raw digest bytes, not text or reversed words. All offset/length/count arithmetic is checked before allocation/read, including file offset + 48 + payload_bytes. Maximum payload per record is 67108864 bytes; a larger block/byte blob fails capture explicitly (no silent splitting or complete trace claim). A reader can impose a smaller documented total-memory budget, but must not silently discard definitions and continue replay. A file cannot exceed INT64_MAX bytes.

## Header (256 bytes)

The field-by-field offsets are in S2_SCHEMA's TraceHeader table; these fixed values are required:

| Field | Meaning / validation |
|---|---|
| magic[8] | bytes `53 32 54 52 41 43 45 00` (`S2TRACE\0`) |
| version, header_bytes | 1, 256; other values rejected |
| packet_schema, block_schema | 1, 5; other schemas rejected |
| flags | exactly 1 (complete); zero denotes unfinished capture and is rejected for replay |
| shader_options_mask | 7, the S2 subset of M7's defined bits; live viewport bit 8 is excluded |
| xex_sha256 | SHA-256 of the entire original, fingerprint-checked XEX |
| source_sha256 | SHA-256 of the producer's source/build manifest bytes; manifest must be supplied with the capture and contain the source revision and capture adapter version |
| m14_sha256 | SHA-256 of the exact M14 patch manifest; all zeros means no M14 patches |
| translator_version | exact M7 adapter/translator version, currently 7 |
| timing_policy | 1 = preserve verified guest policy; reject unknown policy for replay |
| compiler_fingerprint | M7's DXC+DXIL fingerprint from SHADER_CACHE (xxHash64 chain, compiler major/minor seed) |
| cache_fingerprint | xxHash64 of the exact M7 cache file bytes, seed 0; zero if no persistent cache used |
| guest/internal/window widths and heights | declared initial extents; guest/internal positive, window pair may both be zero (minimized); later extents are in FrameInfo |
| simulation/presentation rate numerator/denominator | separate positive, reduced rational sources; a display repeat never advances simulation |
| route_sha256 | SHA-256 of supplied route/input manifest bytes (includes asset identity, checkpoints, color policy and input stream identity) |
| input_seed | exact u64 deterministic input seed |
| record_count | total following records **including footer**, at least 1 |
| reserved | zero |
| checksum | xxHash64(header bytes 0..247), seed 0 |

All mandatory source/route/XEX fingerprints are nonzero. Fingerprint mismatch is a policy difference or incompatible replay input, never evidence of matching frames. Inspection may report mismatches, but replay/semantic comparison must explicitly account for them. A capture writer first writes an incomplete header, writes all records and footer, flushes successfully, then rewrites/flushed the final complete header and checksum. An interrupted header update is rejected by checksum/count/footer checks.

## Record framing (48-byte header, then payload)

| Offset | Width | Field |
|---:|---:|---|
| 0 | 4 | kind (table below) |
| 4 | 4 | flags, zero |
| 8 | 8 | payload_bytes, <=67108864 |
| 16 | 8 | logical_frame_id |
| 24 | 8 | sequence |
| 32 | 8 | ordinal, starts at 1 and increments exactly once per record |
| 40 | 8 | checksum |

Checksum = xxHash64(concatenation of encoded record-header bytes 0..39 and the payload), seed 0. Exclude the checksum field itself. There is no padding between records. A short header/payload, impossible size, bad checksum, unknown kind, duplicate ordinal/ID, unknown flags, overflow, unexpected trailing byte or missing footer rejects the trace. There is no valid-prefix recovery for replay. Inspection may diagnose the corrupt offset but cannot call the truncated prefix complete.

| Kind | Payload | Frame / sequence |
|---:|---|---|
| 1 Definition | Exactly one complete BlockHeader + fixed prefix/tails | current frame; sequence=0 |
| 2 Packet | Exactly 128 encoded packet bytes | same frame/sequence as PacketHeader |
| 3 FrameEnd | Exactly 112-byte TraceFrameEnd | current frame; sequence=last packet sequence |
| 4 CompletionTicket | Exactly 96-byte immutable CompletionTicket | current frame; sequence=0 |
| 5 CompletionResult | Exactly 32-byte CompletionResult, fence_value=0 | frame=0; sequence=request.published_cutoff |
| 6 Footer | Exactly 48-byte TraceFooter | frame=0; sequence=0; last record in file |

Frames start with any Definition/Ticket/Packet of frame 1 and then increase contiguously by one after each FrameEnd. No frame may be interleaved with another. A global CompletionResult may occur between any two records (frame=0); it is not counted in a frame's checksum/counts. CompletionTicket IDs are declared once, before any packet or result referencing them, and each ticket has exactly one final result by footer. Failed/cancelled completions can be inspected but reject successful replay. Pending is not a final wire result. Result fields obey S2_CONTRACT, including exact owned readback byte length. Global result blobs must have been defined earlier within a frame; late results may therefore require the writer to retain a frame until its relevant definitions/results are serialized.

Packet sequence starts at 1 and increases exactly once per Packet across all frames; non-packet records never increment it. Definition/Ticket sequence 0 is a framing sentinel, not an ordering escape. Completion cutoff/dependency cannot refer beyond the already recorded published packet sequence. A ticket record may precede the ReadbackPacket it requests, and its cutoff excludes that future request packet. An output GPU version's producer_sequence is the sole permitted forward **sequence** reference: the actual packet at that sequence must produce that version before any read. No forward **object ID** reference is allowed.

## Definitions and binary block payloads

BlockHeader offsets are id=0(u64), kind=8(u32), schema=12(u32), byte_length=16(u64), fixed_bytes=24(u32), reserved=28(u32). `byte_length` must equal this record's entire payload length. `fixed_bytes` must equal the exact prefix in the S2_CONTRACT block-kind table. Prefix fields, section entries and arrays are encoded at S2_SCHEMA offsets by individual scalar writes. Sections have explicit count/stride/length and follow the prefix with no gaps; see S2_CONTRACT's strict section rules. ID zero cannot be defined. All definition IDs are globally unique across block kinds, even after Release; redefining even identical content is an error. Unknown block kind or schema is rejected, not skipped.

Before writing a definition, recursively write every nonzero definition ID it references. Already defined IDs are reused. Allocation provenance may be absent to avoid an allocation/provenance cycle; provenance labels can subsequently reference that allocation. A required missing ID, wrong kind, cyclic definition graph, dangling snapshot range, invalid element count, nonzero reserved byte, unknown enum or inconsistent duplicate packet/recipe field rejects the trace. ByteBlob content_hash is verified over exactly the raw section bytes, including an empty blob (use xxHash64 of empty input, not zero). Definition hashes do not authorize aliasing unrelated resource lifetimes.

Block schema 5 uses the current prefixes in S2_CONTRACT/S2_SCHEMA, preserving
all earlier member offsets. ResourceVersion, StateBlock, ConstantBlock,
VertexSet, TextureView, SurfaceView and FrameInfo are 120/144/64/72/248/128/136
bytes respectively. Their nonempty tails start at those sizes. Schemas 1--4
are incompatible and rejected; packet schema and framing remain 1.

SurfaceView's original-header association is at 88/92/96; TextureView's is at
168/172/176: source_address:u32, present:u32, bytes:ByteBlobId(u64), encoded
individually little-endian. Present means nonzero provenance address and an
earlier ByteBlob containing exactly 40 surface or 52 texture bytes in original
guest order. Absent means all three fields zero (no original header pointer).
See S2_CONTRACT for the exact original reads, native host-default treatment,
ownership and capture rules. These blobs belong to the view dependency closure,
including Resolve's source_view/destination_view. Validate them even when the
recipe is unverified; retain them after overwrite/free/reuse and Release of an
older frame. Canonical comparison ignores the source address label while
comparing presence and owned content. Captured raw headers do not independently
verify GPU layout or make verified=0 recipes replayable.

ResolveRecipe's appended associations encode source_address:u32, present:u32,
bytes:ByteBlobId(u64) at offsets 160/164/168 (vector) and 176/180/184 (descriptor).
These fields are individual little-endian scalars; the referenced ByteBlob data
is unmodified guest byte order. Presence must be 0/1. Absent means all three
fields zero; present means a nonzero blob ID and the specified source address.
Emit both present operand blobs as earlier Definition records in this same trace, with exactly
16 vector bytes and 64 descriptor bytes. Vector provenance is entry r10 aligned
down to 16 (r10=0 selects the original default); descriptor provenance is the
u32 pointer at entry r1+100 (zero selects absence). Validate alignment and
consistency with original RawArguments as specified in S2_CONTRACT. Guest
addresses are diagnostic provenance only: replay must never dereference them.
Missing/wrong-kind blobs, wrong lengths or inconsistent associations reject
validation even for verified=0. A structurally valid unverified recipe is
inspectable but cannot yield successful replay. Retained recipes retain their
blob definitions after guest overwrite/free/reuse or Release.

ShaderProgram's `container` must hold the complete original M7-keyed container; recompute `make_key` at load/registration and match stage/options/hash. Reflection bytes are an explicit M7 adapter format, without native structs:

1. u32 reflection format version, exactly 1.
2. Float, integer and boolean range arrays, in that order: each u32 count followed by count pairs `(first:u32,count:u32)`.
3. Vertex-fetch array: u32 count, then 11 words per fetch in M7 VertexFetch declaration order: instruction, slot, source_register, source_component, stride_words, format, signed_format, integer, offset_words(i32), exponent_adjust(i32), rounded_index.
4. Texture-slot array then sampler-slot array: u32 count followed by count u32 slots each.
5. Interpolator array: u32 count, then four u32 words per entry: index, usage, usage_index, register_index.
6. u32 fetch_descriptor_bytes, exactly 48*vertex_fetch_count, then EOF of blob.

Translator version 5 is required; legacy versions 2/3/4 and unknown versions are rejected. Texture and sampler reflection arrays each permit up to 32 distinct physical Xenos slots 0..31. TextureBinding.slot preserves that physical slot; stage-local descriptor normalization belongs to host materialization. Apply M7's register/slot/range limits, validate counts against remaining bytes before allocation, and preserve fetch instruction order. These are the reflection fields of M7 SHADER_CACHE v1; the additional leading format version and omission of compiled binaries are intentional. Reflection=0 denotes an unresolved/failed translation: inspect it and join the shader-use ledger, but reject replay requiring that program. It does not authorize skipping the draw. Defaults=0 means no external defaults blob; original defaults remain in the owned container. Otherwise defaults blob is: u32 version=1, u32 range_count; for each range `(stage:u32,kind:u32,first_slot:u32,slot_count:u32,byte_length:u32,reserved:u32=0)` followed immediately by raw default bytes. Stage/kind/length/slot rules match ConstantRange and there is no trailing padding. This includes declaration/default metadata in identity even when physical instructions are identical.

Raw state values use their named width and guest semantics; shader resource/fetch descriptors reference logical versions and recipes. No M6 descriptor assignments, PSO pointers or host raw-arena offsets are persisted. Completion control payloads and packed constants are described in S2_CONTRACT. A decoder must preserve canonical field values and original source bits to explain a divergence; host-specific materialization is a separate replay stage.

B1 Resume 2 appends StateField keys 45..48 without changing schemas, layouts or
existing key values: two-sided stencil enable (0/1), back reference, read mask,
write mask (0..255). Each has index=0. Preserve these independently of the
front triplet. A stencil-enabled draw requires key 45; enabled two-sided
stencil additionally requires 46..48. Unknown keys and invalid values/indices
are rejected; incomplete enabled state remains inspectable but not replayable.

## Packets and frame closure

Packet kind 1=Draw, 2=Clear, 3=Resolve, 4=EndFrame, 5=Upload, 6=Readback, 7=Release. Fields and offsets are exactly S2_SCHEMA's respective Packet table. Draw's common header occupies 0..31, six immutable IDs 32..79, eight argument words 80..111, provenance 112..119 and capture batch 120..127. All other packet forms use the common header, named body 32..63 and 64 zero reserved bytes. Byte lengths/flags/required IDs and duplicate-field consistency are checked per S2_CONTRACT. Packet PC/LR can be zero for synthetic input; otherwise retain the source addresses. Safety failures are fatal even in production.

Every frame contains exactly one EndFramePacket, which is its final Packet. Definitions/tickets may follow that packet only to finish diagnostic serialization of that frame; they cannot conceal extra guest commands. TraceFrameEnd then closes the frame. Its first/last sequences match actual packets; packet_count equals all seven kinds. The six named kind counters plus exactly one EndFrame sum to packet_count. definition_count includes Definition records in this frame only. snapshot_bytes is the sum of raw byte counts in ByteBlob definitions first introduced in this frame; it is trace-owned byte accounting, not a substitute for package B's capture-copy metric. flags=1 means complete and reserved=0. TraceFrameEnd.checksum is xxHash64 of the concatenation of **complete encoded records (48-byte header including its checksum, then payload)** assigned to this frame before its FrameEnd, in file order, seed 0. Exclude global CompletionResults and the FrameEnd itself. No missing FrameEnd is accepted.

Footer.record_count equals the header count and final ordinal, including the Footer. frame_count/packet_count/definition_count match the complete decoded stream. Footer.flags=1, reserved=0. Footer.checksum is xxHash64 of every complete encoded record before Footer, in file order, seed 0; exclude the 256-byte file header and Footer itself. Footer's own record checksum still covers its normal header bytes 0..39 plus payload. EOF must immediately follow. No open frame or unresolved ticket is allowed. A checksummed empty trace can be inspected but is not evidence of a route/frame capture.

## Reader order and comparison

Read and validate the file header, then each framed record in ordinal order. Validate a Definition's bounds and dependencies before inserting its ID. Validate Packet references and producer/version order before emitting semantic operations. Validate each FrameEnd and finally the Footer/EOF/counts/stream hash. Only after full validation may a reader report the trace complete or replay it. An implementation may validate once, then stream replay in a second pass to avoid retaining the entire file. No renderer is needed for structural inspection.

To compare captures with different numeric IDs, pair definitions by creation order and resource lifetime/proven alias identity, full content/recipe semantics and shader key/container, rather than requiring numeric ID equality. Compare first differing packet order, arguments, canonical state, effective fetch words, constant slot/provenance, input/output versions and targets, then inspect image differences. PC/LR and producer labels locate the source. Release does not remove definitions needed by retained frames. Replay uses owned bytes/GPU versions with guest memory unavailable. Do not re-execute guest-visible callbacks/resolves merely to display a retained image.

Trace serialization, hashing, counters and disk I/O exist only in a diagnostic build variant, compiled out of production hot paths. Incomplete capture increments the diagnostic capture_trace_incomplete error; it cannot produce a complete header/footer. Old-build export and reader corruption fixtures belong to B/I. This A1 schema makes no claim that an existing OLD log contains enough payload to replay.

## B1 Resume 5 native/wire boundary (block schema 4)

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

## B1 diagnostic writer and offline Null

B owns src/capture/writer.cpp, compiled only in diagnostic mode. It serializes
owned dependency closures with checked monotonic wire IDs, mandatory ByteBlob,
record/frame/footer hashes and complete framing. Native hashes remain zero.
Selected windows rebase frames/sequences to 1 and reconstruct wire version
history; pre-window GPU contents become explicit unclassified initial versions
unless independently owned. Such a window is inspectable and never certified as
successful replay. CPU snapshots and fixed operands need no live guest memory.
A real backend/readback or retained producer history is required to lift this limit.

CORE_S2_TRACE, CORE_S2_TRACE_HEADER, CORE_S2_TRACE_FIRST and
CORE_S2_TRACE_FRAMES select an exclusive output and bounded window. The header
must be supplied outside measurement, with exact
source/build/binary, original XEX, asset/input and M14 identities. For this
HLSL-reflection-only Null path compiler/cache fingerprints are explicitly zero;
the source manifest records that no DXC/DXIL or persistent shader cache was used.
This is not a DXC-rendered pixel golden. No guessed fingerprint is substituted.
The writer validates through I's shared decoder before writing an incomplete
header, body/footer, flushing, and replacing the header with the complete one.
Capacity, missing dependency, unsupported completion or I/O failure is explicit.

The former diagnostic replay CLI was removed during handoff cleanup.
`tests/capture_test.cpp` retains a classified synthetic Clear/EndFrame exercising the
synchronous Null contract; unresolved views/content/state/Resolve/callbacks
refuse successful replay. Readback is an explicit unsupported error here, never
a zero-filled successful completion. D owns real queue/mailbox/fence integration.
