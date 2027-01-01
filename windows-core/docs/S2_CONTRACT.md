# S2 static contract, packet schema 1 / block schema 5

**Guessed / design values:** the new layouts and enum numbers are the frozen S2 ABI, not recovered Xbox layouts. **Derived:** guest semantics and M7 bindings are sourced separately in [S2_HOOKS.md](S2_HOOKS.md) and [S2_SHADOW.md](S2_SHADOW.md). `<workspace>/docs/S2_DESIGN.md` wins over the Astra draft. A1 adds no capture, queue, backend or game behavior.

The public headers are `src/gfx/contract/{types,blocks,packets,completion,shadow,trace}.h`, namespace `core::gfx::contract`. [S2_SCHEMA.md](S2_SCHEMA.md) lists every field's width and offset. All structures have size, standard-layout, trivial-copy and member-offset assertions. There are no native pointers, handles, containers, atomics or implicit serialized padding. Initialize all unused fields and reserved bytes to zero. A failed layout assertion is an ABI failure, never a reason to pack or truncate a pointer. B1 Resume 4 authorizes appended owned-payload associations; existing field meanings and offsets remain unchanged.

## IDs and immutable definitions

Every `*Id` is a strongly typed u64. Zero means absent; required references must be nonzero. Block IDs share one monotonically allocated, non-reusing namespace for the entire registry/trace session, regardless of kind. The `BlockHeader.kind` must match the reference's type. `CompletionTicketId` has its own monotonically allocated namespace. `CaptureBatchId` identifies an arena lease, not a guest address or Block ID. Frame IDs, packet sequences, ticket IDs, lease IDs and block IDs start at 1; exhaustion fails explicitly. Sequence is global across frames. A lease is established by the producer, transferred by packet publication, and retained by every frame using it; trace replay creates its own lease for each recorded batch number.

`BlockHeader` is 32 bytes: id, kind, schema=5, total byte length, fixed prefix size, reserved=0. A fixed block has total length equal to its prefix size. A variable block contains the fixed prefix followed by the sections below in declaration order, tightly concatenated, without alignment gaps. `Section` is `(offset,count,stride,byte_length)` in u32s; offset is relative to the start of the block, and `byte_length == count * stride`, calculated in a checked wider type. Empty sections are four zero words. Nonempty sections start at the next unused byte after the prefix/previous section. No overlapping, out-of-bounds or trailing bytes are permitted. Decode fields individually; a tail need not be aligned for a C++ typed pointer.

A1b introduced owned Resolve operands; schemas 3/4 added original headers and
raw Clear binary64 depth. Schema 5 appends the B1 suffixes listed below without
moving existing members. All definitions use schema 5; schemas 1--4 are
incompatible and rejected. Packet schema and S2TRACE framing remain 1.

| Block kind | Fixed prefix | Tail section(s), entry size |
|---|---|---|
| 1 ByteBlob | 56 | `bytes`: u8, stride 1; `content_hash` = 0 in memory; xxHash64(raw bytes, seed 0) on wire |
| 2 Allocation | 80 | none |
| 3 Resource | 56 | none |
| 4 ResourceVersion | 120 | `initialized_ranges`: InitializedRange, 16 |
| 5 ShaderProgram | 80 | none; container/reflection/defaults are owned ByteBlobs |
| 6 Declaration | 56 | none; `elements` is a ByteBlob of `element_count * element_stride`, stride exactly 12, count <=16 |
| 7 StateBlock | 144 | `raw_states`: RawState, 16; `values`: StateValue, 16 |
| 8 BindingBlock | 48 | `textures`: TextureBinding, 64 |
| 9 ConstantBlock | 64 | `ranges`: ConstantRange, 48; `raw_writes`: RawConstantWrite, 32 |
| 10 VertexSet | 72 | `fetches`: VertexFetch, 56 |
| 11 IndexBinding | 64 | none |
| 12 TargetSet | 48 | `targets`: TargetBinding, 32 |
| 13 Provenance | 48 | `ranges`: ProvenanceRange, 48 |
| 14 TextureView | 248 | `mips`: MipLayout, 48 |
| 15 Sampler | 104 | none |
| 16 SurfaceView | 128 | none |
| 17 ClearPayload | 136 | `rectangles`: Rect, 16 |
| 18 ResolveRecipe | 192 | `raw_arguments`: RawArgument, 16 |
| 19 FrameInfo | 136 | `callbacks`: CallbackOperand, 32 |
| 20 UploadRecipe | 88 | none |
| 21 ReadbackRecipe | 72 | none |

All byte ranges are half-open. Addition/multiplication, allocation lifetime, active writer state and complete source span are validated at publication. Registry lookup must not silently replace a missing definition. All fields named `reserved`, `reserved_word` or `reserved[]` are zero. Unknown enum values, flag bits or state fields are errors. The following are the only non-reserved flags: Draw flags 1=indexed and 2=UP; ProvenanceRange flags 1=source unknown, 2=source is device shadow; MipLayout flags bit 0 selects mip storage rather than base storage. Other `flags` fields explicitly named as guest flags (ClearPayload/ResolveRecipe) retain the full guest value and are validated by their verified recipe. `verified` is 0 or 1; an unverified resolve is inspectable but cannot be replayed as a successful operation.

### Owned Resolve operands

ResolveRecipe has two independent owned-payload associations. Each source address
is a guest u32 provenance label, never a pointer dereferenced by replay. Presence
is exactly 0 or 1; when absent, address and ByteBlobId are both zero. When present,
ByteBlobId is nonzero and names a ByteBlob defined in the same trace/registry
session, retained for every use of the recipe.

- `vector_source_address`, `vector_present`, `vector_bytes`: present exactly when
  entry r10 is nonzero. The source address is `u32(r10) & ~15u`; it must be 16-byte
  aligned. Own exactly 16 bytes starting there, without conversion or packing.
  Entry r10=0 selects the original
  default-vector path and has no vector blob. RawArgument location 10 preserves
  the original unaligned r10, not the word at entry stack +92.
- `descriptor_source_address`, `descriptor_present`, `descriptor_bytes`: present
  exactly when the guest-endian u32 pointer loaded from entry r1+100 is nonzero.
  That pointer is the source address; own exactly 64 bytes starting there. A zero
  pointer has no descriptor blob. RawArgument location `0x10000+100` preserves
  the original pointer value. Both original argument entries are required even
  when zero. The 64-byte span is the decided capture bound,
  not a claim that its full semantic layout is recovered.

Capture validates the entire source span and copies it before publishing the
immutable recipe. Equal source addresses never authorize reusing stale bytes:
capture A, overwrite, capture B must retain A's and B's respective owned content.
Validate association presence, provenance against original arguments, reference
kind/existence and exact blob length even when `verified=0`. Missing referenced
blobs are validation errors, never a default operand or permission to read guest
memory. Unverified recipes with valid owned operands remain inspectable and
still refuse successful replay; the blobs alone do not verify a recipe.

### Owned original view headers (B1 Resume 4)

SurfaceView appends `header_source_address:u32`, `header_present:u32` and
`header_bytes:ByteBlobId` at 88/92/96. TextureView appends the same association
at 168/172/176. These are provenance-only guest addresses. Presence is 0 or 1;
absent means all three fields zero, present means nonzero address/blob and an
owned ByteBlob of exactly **40 surface bytes** or **52 texture bytes**.

The source pointer is the selected original surface header, or the original
texture header from which the view was captured; absent means no original
header pointer (including synthetic fixtures). Capture owns the full fixed
prefix before publication. A nonzero native GuestDevice header also preserves
its actual prefix bytes; its allocation remains explicit host-default storage.
Native color/depth handles supply only the verified packed dimensions at +36
for the original viewport setter, updated at create/reset. Never infer Xbox
eDRAM metadata from their remaining zero raw fields.

**Verified evidence:** original Resolve helper `824F99B8` reads the selected
source's halfword at +24 (`private/raw/ppc_recomp.52.cpp:107--108`); the original
viewport path reads the selected surface word at +36
(`ppc_recomp.50.cpp:9727`). Thus the surface capture span is [0,40). Resolve's
destination texture reads +28/+32/+36/+40/+48 (`.52.cpp:152--205`, also
`:2227--2245`), requiring [0,52). These are fixed capture prefixes covering the
cited reads, not a claim that all object fields or GPU layout semantics are
recovered. The effective six fetch words remain separate and unchanged.

Validate presence, exact length, reference existence and kind even for an
unverified resolve. The view/recipe lease retains each header blob through
same-address overwrite/free/reuse and retained frames. Equal addresses never
reuse stale bytes. Missing/wrong-sized blobs fail validation; they never permit
a live guest read. Header bytes alone do not verify a resolve recipe.

## Resource and state meaning

Allocation identity denotes one lifetime. `generation` is the observed nonzero allocation generation, not a pointer hash. `backing` is zero except for a proven alias; a verified alias refers to the existing backing allocation plus checked `backing_offset`. Guest view, verified alias, eDRAM storage and host-default storage are distinct `StorageKind`s. Independent mappings are not aliases merely because a physical-address mask matches. Allocation provenance may be zero to break the allocation/provenance definition cycle; a later Provenance definition can refer to that allocation. Host-default handles have no invented Xbox eDRAM address.

Resource identity denotes semantics within an allocation lifetime. ResourceVersion identity denotes immutable content, with a per-resource version number starting at 1 and a strictly increasing `version`. On wire, `previous` is zero for the first version and otherwise names an earlier version of the same resource. In B native materialized CPU/GPU versions it is zero: it is history metadata, and retaining it would retain every old payload. CPU_patch keeps its functional previous dependency; B publishes materialized cpu_snapshot versions instead. The diagnostic writer reconstructs monotonic wire history without mutating native definitions. `byte_offset/byte_length` denote the affected range within its allocation. CPU snapshot owns the entire range in a ByteBlob; CPU patch owns the replacement range and inherits bytes outside it from `previous`. For both, blob length equals byte_length. GPU writes/resolves use `bytes=0` and `producer_sequence` identifying the ordered producer packet; CPU-origin versions use producer_sequence=0. A GPU version may be defined before its producer packet, but cannot be read before that producer; the producer may refer to its own output. No concurrent producer, alias or reuse invalidates an older version. Partial updates preserve all unaffected bytes.

B2 stores native ByteBlob payloads as shared immutable written spans. These are
private registry storage, not new wire records or CPU_patch history. Lease.block
materializes a contiguous definition on demand, owns it for the lease lifetime,
and never reads the guest. The diagnostic writer emits the existing complete
ByteBlob format. The synchronous Null consumer does not materialize payloads.
Allocation/kind owns one current version; fetch offsets and lengths remain in
the binding/view. Unwritten physical allocation padding remains unclassified.
Production/cost capture exceptions invalidate the current frame and cached
resource contents, count the failure, and resume capture at the next frame;
guest work continues. Diagnostic capture remains strict. This does not permit
dropped packets inside D's queue or a successful incomplete diagnostic trace.

### Capture change detection (B4f)

**Owner decision:** production and cost rely on the Xbox 360 asynchronous D3D
usage contract. Memory referenced by submitted draws must stay stable except
through synchronized writers: Lock/Unlock (including NOOVERWRITE/DISCARD), ring
finish, other verified writer hooks and ordered GPU writes such as Resolve.
Unhooked writes to pending draw inputs violate that contract.

Change detection uses the EndFrame write-watch poll (4 KiB pages) and those
writer boundaries. Draws never poll. Clean memory-backed ranges reuse their
owned blocks without reading guest payload bytes. Dirty-page consumption checks
only the intersection with the consumed range, once after each dirty event;
unconsumed dirty bytes remain pending, including other bytes on the same page.
Completed writers retain their synchronized snapshots/patches; GPU writes update
physical aliases. Retained leases keep the preceding immutable bytes.

`CORE_CAPTURE=diagnostic` additionally verifies every consumed range against its
CPU observation on every draw. Newly observed holes receive a diagnostic-only
baseline without classifying unknown/GPU output. Differences after dirty handling
count as `contract_violations`; the first eight log frame, sequence, PC, address
and size. Frame and run totals expose missing writer hooks, even outside the
measurement window. Production/cost compile out verification and its counters.
UP/raw-source entry publication and the device/header/declaration mirrors still
compare their bounded inputs at their existing consumption boundaries.

The decision is architectural, not proof of complete writer coverage: the
[writer ledger](S2_WRITERS.md) still contains open paths. GP/TA diagnostic runs
must establish the route evidence. A violation requires a writer-hook fix;
it does not authorize production per-draw polling or clean-byte comparison.
Write watch supplies dirtiness, never allocation lifetime or synchronization.

TargetBinding uses slot 0..3 for color and 4 for depth/stencil; aspects are a bitmask: color=1, depth=2, stencil=4. `before` is zero only for newly undefined storage; `after` is a distinct output version for a write. A read-only attachment has after=before. The same aspect bits apply to SurfaceView and ResolveRecipe. Surface/texture format numbers, swizzles, sign/gamma, tiling, pitch, dimension and sampler values retain the decoded Xenos semantics, not D3D12 enums. Texture dimension is 1=1D, 2=2D, 3=3D, 4=cube; endian is M7's 0..3. Boolean fields use 0/1. `packed_tail` is the decoded packed-mips boolean. MipLayout offsets are relative to the version selected by flags bit 0 (0=base_version, 1=mip_version); mip_version=0 selects base_version for either value, with the respective base_offset/mip_offset still applied. Row/slice pitches and byte length include the guest layout's padding. Unknown layouts stay open in A2, rather than being assigned guessed executable semantics.

StateBlock owns both original packed words (`RawState`: device-relative offset, width 1/4/8, zero-extended value) and effective values (`StateValue`: StateField, index, value). Raw states sort by offset then width; canonical values sort by field then index; duplicate keys are invalid. Values use original numeric guest enums and IEEE-754 binary32 bit patterns in the low 32 bits; upper bits zero. Bool values are 0/1. Per-RT blend/write fields index by slot 0..3; clip-plane values index by plane*4+component; blend_constant indexes RGBA 0..3; all other fields use index=0. Enabled state must be complete for the reachable recipe. Unsupported state is an explicit error, not a default. Topology class is 1=point, 2=line, 3=triangle, 4=patch (not currently verified); primitive remains the original guest enum in DrawPacket. Rect uses signed logical left/top/right/bottom, right/bottom exclusive. Viewport words are the six guest x/y/width/height/minZ/maxZ binary32 words.

BindingBlock uses physical Xenos texture slots 0..31 in both stages, sorts by (stage,slot), contains precisely the shader's used texture slots, and preserves all six effective fetch words plus logical content/view/sampler IDs. Type-zero fetch alone does not authorize unbinding. VertexSet entries follow M7 reflection instruction order, including palette fetches; each owns a bounded raw version range, fetch words, byte stride and endian. `declaration_element=UINT32_MAX` means no declaration element is needed. Register-indexed fetches retain the full reachable range unless a tighter bound is proved. IndexBinding width is 2 or 4 bytes; conversion happens once per version in M6. Neither block contains host arena offsets. Arena relocation or epoch changes rebuild host FetchConstants, never mutate the definition.

ConstantRange sorts by (stage,kind,first_slot), with no overlapping slots of the same stage/kind. Float4 bytes are guest big-endian words, 16 bytes/slot. Packed-loop bytes are big-endian packed words, 4 bytes/slot, with 16 slots per stage. Boolean-bits bytes are big-endian u32 words, one bit/slot; first_slot is a multiple of 32, slot_count is a positive multiple of 32, length=slot_count/8. The pinned renderer's used low 16 bits of each stage are preserved inside its 32-bit word. Ranges refer to owned bytes plus provenance; gaps retain original slot numbers. Declaration elements and container bytes likewise retain guest byte order. M6 reconstructs original slots and performs endian/loop unpack; it never concatenates disjoint ranges as a new slot layout. Inline-source uncertainty is recorded as shadow provenance, not a guessed object identity. Provenance stage/kind/first/count are zero when not applicable, with constant_kind=0 meaning not a constant.

ShaderProgramId maps one immutable full `(hash,stage,options,translator_version)` and its complete owned original container to an M7 `ShaderKey { hash, type=ShaderType(stage), options.bits=options }`. The version is checked separately against M7 translator_version (currently 7). M7 `make_key(container,options)` validates/hashes at registration, and the registry retains `shared_ptr<const TranslatedShader>` out of band. A 64-bit hash collision must compare full container bytes and reject a conflicting key; it cannot merge programs. Draw performs no `make_key`/`get`, validation, hashing or translation. S2 option bits are M7 raw=1, normal=2, alpha=4 (raw+alpha=5), not old specialization numbers; the live viewport bit 8 is excluded. Defaults belong to the program. Reflection/default blob encodings are in S2_TRACE.

B2's Null capture caches exact original containers for the run and dispatches
key validation/hash and HLSL reflection to one registration worker. First use
waits if reflection is not ready, then publishes immutable shader IDs once.
Subsequent draws and recreated objects with the same container reuse those IDs.
This first-use wait is measured, not a claimed latency bound. PS1/PS5 share
reflection because M7 computes it before specialization replacement.

M7 bindings are unchanged: one raw byte arena at t0/space5; 48-byte FetchConstants per reflected instruction at b5/space4; VS/PS/shared/palette/loop at b0..b4/space4; textures t0/spaces0..2 and samplers s0/space3. Instruction offset/stride words multiply by four with checked signed offset normalization. All descriptor bases are checked u32 host arena offsets. Shared constants also depend on binding descriptor assignments, state and target extent; fetch constants also depend on reflection/declaration and arena epoch. Constants ID alone cannot cache these buffers. GPU addresses and descriptor indices belong exclusively to M6.

### Appended stencil state keys (B1 Resume 2)

Existing StateField values 1..44 and all layouts remain unchanged. Append
45=`two_sided_stencil_enable` (Boolean), 46=`back_stencil_reference`,
47=`back_stencil_read_mask`, 48=`back_stencil_write_mask` (each 0..255).
All four use index=0. With stencil enabled, key 45 is required; when it is 1,
keys 46..48 are also required. Do not derive them from front-face values.
Capture preserves these independent values even when disabled.

**Verified original byte mapping:** RB_DEPTHCONTROL at +10548 bit 7 is set by
824E71B8 (`private/raw/ppc_recomp.50.cpp:4124`). The front reference/read/write
setters 824E7390/73B0/73D0 store at +10499/+10498/+10497
(`:4416/:4440/:4464`). Their independent back counterparts
824E73F0/7410/7430 store at +10495/+10494/+10493
(`:4488/:4512/:4536`). Thus a big-endian u32 at +10492 decodes reference
as `word & 255`, read mask as `(word >> 8) & 255`, write mask as
`(word >> 16) & 255`. The unused top byte remains in RawState. The front
word at +10496 uses the same byte order. Original default-table entries at
82AD0A60 + 12*(state/4), states 0x84/88/8C and 0xA0/A4/A8, map to these
setter/getter pairs with defaults 0/FFFFFFFF/FFFFFFFF respectively.

## Packets, completion and queue ownership

Every packet is 128 bytes, aligned to 64, with common 32-byte header. DrawPacket's exact draft offsets remain unchanged, including six IDs at 32..72, primitive at 80, signed base vertex at 100, provenance at 112 and capture batch at 120. Non-draw packet flags are zero. Unindexed draw has index_binding_id=0, index_count/first_index/base_vertex=0; indexed draw has a nonzero IndexBinding and index_count, with vertex_count=0 (the complete bounded VertexSet supplies fetch ranges). first_vertex is zero on indexed draws. UP owns bytes before return; its first vertex is relative to the owned range. Indexed-UP is reserved structurally but has no verified entry. instance_count is exactly 1 until semantics are verified. restart_mode is 0=off, 1=16-bit sentinel, 2=32-bit sentinel; sentinel is all ones. All unused fields are zero.

Clear's flags/color/depth/stencil, original rectangles, viewport, scissor/enable and raster-rectangle mode are in ClearPayload. No rectangles means the captured viewport clipped to the bound target and enabled scissor; explicit rectangles are clipped to that same region. A nonnull source pointer with zero count is an original no-op and emits no ClearPacket. Empty clipped regions are no-ops. Capture preserves guest logical coordinates without OLD aspect patches; M6 transforms them against captured target extents. scissor_enable is 0/1; raster_rectangle_mode preserves the original byte in a u32, and bits 0x30 remain unsupported until verified. ClearPacket targets must equal payload targets. ResolveRecipe carries precise input/output versions, source rectangle, destination position/subresource, raw guest flags, sample/aspect/clear semantics and original arguments. RawArgument.location=3..10 means GPR, 0x100 means f1 binary64 bits, 0x10000+N means u32 byte offset N from entry r1 (N aligned to 4); entries sort by location. `sample_mode=0` preserves unresolved guest recipe semantics, 1=sample zero, 2=average; only a proved recipe may set verified=1. Rectangular copy is default; aliasing requires proven compatible full subresources and old-content preservation before rewrite. Resolve ticket is zero unless a completion is required.

EndFrame names the immutable FrameInfo and final GPU image version, closing one logical guest frame. `FrameInfo.extent_epoch` changes on resize; the three extents preserve guest/internal/window distinctions. Timing policy 1=preserve verified guest policy; other values are reserved. Rate fields are reduced positive rationals from separate simulation and display sources; they are not fixed 60/120 constants. Color space is 1=linear, 2=sRGB; pixel format is the declared guest format. M14 patch identity and exact color policy must match the trace/golden manifest. Host display IDs and display repeats do not advance logical frame or simulation credit. Zero window width/height denotes minimized; no GPU busy polling follows from that state.

Upload recipe describes owned bytes, destination range and optional texture subresource view. UploadPacket duplicates must match recipe version/blob. A zero texture_view denotes a raw buffer. ReadbackPacket requires a preceding ticket and matching source/range recipe. Release identifies a definition and the last packet sequence that may use it; it retires the guest/registry association, not the retained bytes/GPU storage. Its sequence must exceed last_use_sequence. No later new packet reference is legal; a retained earlier frame may replay it. Physical reclamation waits for both fences and reference release.

CompletionTicket is an immutable 96-byte request; CompletionResult is a separate 32-byte value. Mutable scheduling state, synchronization and events are out of band. The caller acquires the last fully published packet sequence as published_cutoff and records the exact producer_dependency <= cutoff. M6 consumes through cutoff before submitting/fencing the dependency; it cannot skip writes still in the ring. Readback names version/allocation/range; only the validated guest-side caller copies the owned result ByteBlob back after completion. The ticket's allocation is the version's allocation. Free/reuse cancels rather than writing to a new lifetime. Callback requests preserve type/PC/context; callback type scheduling remains open, so no assumption that every type completes at present. M6 reports completion to the guest scheduler and never executes guest code. Flush/create/reset/shutdown use the same separate mailbox: create/reset control_payload is 31 little-endian presentation u32 words, otherwise zero. Unused ticket version/allocation/range/callback fields are zero. Result complete=1 has error_code=0; cancelled=2 or failed=3 has a nonzero implementation error_code and bytes=0; pending=0 is not a final result. Readback success has exactly the requested byte length; non-readback success has bytes=0. Fence values are host-local opaque numbers and are zero in traces.

Only the registered graphics-owner producer writes the 4096-slot SPSC ring (524288 bytes). RingSlot overlays the seven packets; cursors/events are not part of slot storage. Complete all immutable definitions/references before release publication; consumer acquires publication before reading, then releases head after taking references. A consumed slot is not permission to recycle payload. A second producer is an error. Worker publications use per-resource synchronization; worker completion requests use an independent bounded mailbox which wakes M6 even while the owner waits for that worker. The caller releases locks needed by M6 before waiting. Control/mailbox service and partial-batch submit before EndFrame must always be possible.

At most two logical frames are working, plus one retained previous frame. Full/empty/frame-credit waits use event predicates and respond to failure/shutdown; GPU waits use completion events. No spinning or dropped packets. Payload/descriptor/upload storage have separate bounded byte budgets and fence/reference reclamation. Exhaustion of unsealed/retained bytes requires controlled bounded growth or a reported capacity error that wakes both sides; never wait on reclamation that needs the same unfinished frame. Retained replay must not repeat guest-visible callbacks/resolves. Production compiles diagnostics out completely; trust-boundary validation stays. Capture cost, including writer snapshots, is package B's <=2.0 ms i7 pass condition, not an A1 measurement.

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

## B1 schema 5 classification and owned suffixes

**Design values / owner decisions (Resume 6), not recovered guest structs.**
Unclassified StorageKind=5 gives a bounded logical identity without a proved
physical mapping. ContentOrigin=5 has producer_sequence=0 and either no bytes,
or an exact full-sized owned ByteBlob with sorted nonempty InitializedRange
intervals describing which bytes are known. Zero-filled holes are placeholders,
never valid content. Every use blocks successful replay. Known cpu_snapshot,
cpu_patch and GPU-origin rules retain their existing meanings. ResourceVersion
writer is optional owned provenance; its native snapshot history is described above.

SurfaceView.unclassified@104 and TextureView.unclassified@184 are 0/1;
classification_reserved is zero. With SurfaceView flag 1, decoded bytes 32..87
are zero and ignored; its original 40-byte header association is required.
The 8-byte header-tail association at 112/116/120 preserves original +40..47,
including guest format and eDRAM allocation size; if present its source is
header_source_address+40 and it requires the first association. Evidence:
original 824F39B0/824F3FC0 in private/raw/ppc_recomp.51.cpp:22503--22850,
23407--23580; upstream docs/native-clear-contract.md. A verified alias allocation
carries the eDRAM backing offset; SurfaceView offsets remain relative to that
alias. Host-default handles use the native presentation profile, never zero
header fields as invented eDRAM. The separate profile sample count is 1<<mode
for verified modes 0/1/2.

With TextureView flag 1, decoded bytes 32..167 and 208..215 are zero and ignored.
Require either the original 52-byte object header or the original 24-byte effective
fetch association at 192/196/200. The latter covers physical slots 26..31 and
missing/type-zero requested objects without inventing a header. Associations use
the same presence/address/owned-exact-length rules as A1b. Optional raw base/mip
associations at 216/220/224 and 232/236/240 retain logical immutable versions even
when layout is unknown; addresses are provenance, never replay pointers.
Present=1 requires nonzero source and ResourceVersionId, absent requires all zero.
Classified base captures and selected mip captures must agree with the
respective decoded versions; an unused raw mip association may remain owned.
`numeric_integer` is 0/1; `exponent_adjust` is signed -32..31. Their existing fetch
bits were previously only raw; all older decoded fields keep their meanings.
Unclassified Resolve source/destination views require verified=0.

StateBlock.unclassified@136 permits missing shaders and topology_class=0,
retains validated raw/canonical records, and blocks successful replay. Fully
classified states retain completeness rules. Shader default metadata is owned
inside the original validated container at registration; typed defaults may be
absent. B takes effective constants after original binds/default installers.
Reflection uses the current M7 physical integer domain VS 0..15 / PS 16..31;
per-stage packed-loop storage remains 16 words. A zero instruction stride is
valid M7 register-indexed fetch behavior, not an empty source span.

VertexSet.up_source_address/stride/bytes at 56/60/64 retain exact UP operands.
An UP Draw requires a ByteBlob of vertex_count*up_stride bytes, including an
empty blob for a zero count; non-UP suffixes are zero. Source address is
provenance only; unchanged pointer never authorizes stale content reuse.
ConstantBlock.raw_writes follows ranges and preserves packet-producer input
before dirty retirement. unit_bytes is 4 or 64, mask is the full original u64
(MSB-first group order); blob length is popcount(mask)*unit_bytes. PC, source
address and register base retain original operand labels. No guessed replacement
of ordinary constants occurs. Original inline 8243D728 is observed only after
its final group store, with an explicit device operand surviving ABI localization.

FrameInfo.callbacks preserves type/routine/context, caller PC/LR and published
cutoff. Routines are nonzero/aligned; cutoff cannot exceed published sequence.
The callback phase is unverified and its presence blocks successful replay.
These are observations, not completion tickets or permission for Null/M6 to
execute guest callbacks. Diagnostic windows rebase cutoffs, mapping pre-window
cutoffs to zero. Original guest dispatch remains unchanged.
