# M7 shader library and cache

`sfr_shaders` is an offline/host-only static C++20 library. Its public interface
is `src/shaders/shader_library.h`. It owns bytecode and reflection, with no
D3D12/plume device objects, guest memory, runtime, refresh-rate or aspect-ratio
dependency. The existing XenonUtils target is used only for offline decoding
of the fingerprint-checked game executable. No files outside this worktree
are written and no binaries or game assets are committed.

## Identity and translation

The `microcode` argument is the complete original Xenos shader container:
physical instruction bytes plus constant/default/declaration/interpolator
metadata. Metadata is part of the program: two identical instruction streams
with different default constants or vertex declarations must not share a result.
`make_key` validates the container and computes xxHash64, seed 0, over exactly
these bytes. `ShaderKey` adds the stage and options. Hashes, checksums and
serialized integers are independent of native object layout and byte order.

Options are a 32-bit bitfield. Bit 0 enables raw fetch (the default); bit 1
selects XenosRecomp's R11G11B10 normal specialization; bit 2 selects alpha test.
Bit 3 selects the live viewport epilogue (pixel-space VTE and a uniform z flip).
Other bits are rejected. Both backends materialize the same specialization
value and produce complete stage shaders, not DXIL libraries requiring a link.
Vulkan uses DX layout, Vulkan 1.2 SPIR-V and vertex Y inversion.

`get` returns a shared immutable result. A promise is installed under a mutex
before compilation, so concurrent requests for one key share one translation,
including an exception on failure. Different keys can translate concurrently.
When distinct containers emit exactly identical HLSL, an additional per-library
single-flight table shares their compilation. Every key retains its own
reflection and disk record. This table is released with the library; its
`compiled` statistic counts distinct successfully compiled programs.
`prewarm` owns its manifest and returns a background future; keep the library
alive until that future finishes. Each prewarm uses 1–6 workers. Startup preparation selects the worker count. There is one writer per cache path, enforced with Windows file
sharing. Different callers should share the same library instance.

DXC is called in process through `IDxcCompiler3`. The pinned compiler and its
sibling `dxil.dll` validator are loaded explicitly; the validator must be
present to sign DXIL for real hardware. No process is launched per shader.
Every compiled DXIL container also passes an explicit `IDxcValidator` check
through that pinned `dxil.dll`; failures retain the validator diagnostics.
`SFR_DXC_DLL` is a CMake file-path setting, defaulting to the brief's existing
`<local-benchmark>/cur-pdb/play/shader-tools/dxcompiler.dll`.

## Raw fetch binding contract

VS entry points receive only `SV_VertexID`; vertex buffers remain raw bytes.
Each vfetch executes at its original program point, including register-indexed
skinning fetches, predicates, destination swizzles, mini-fetch inheritance and
zero/one/keep components. Register 0 starts with the vertex ID in X. There is no
CPU vertex conversion. The legacy input-layout path is selected with options
bit 0 clear and exists for comparison.
The decoder's component loop is unrolled to avoid DXC emitting an integer
constant width array, which crashes older stock WARP compilers (DXC issue
[#4786](https://github.com/microsoft/DirectXShaderCompiler/issues/4786)).

Reflection gives the float/int/bool upload ranges used by the emitted program,
texture and sampler slots, interpolators, and one `VertexFetch` per instruction.
Relative constant indexing conservatively covers the declared array. Constants
defined within the shader do not require an external upload. `VertexFetch`
contains the Xenos fetch constant slot, source register/component, instruction
format/stride/offset/exponent and index rounding. Slots are
`constIndex * 3 + constIndexSelect`, including slot 94 for palette fetches.

Bind the mirrored byte heap as `ByteAddressBuffer`, t0/space5 (Vulkan binding
0/set5). Bind `FetchConstants[]` at b5/space4 (Vulkan binding 5/set4), in the
order of `reflection.vertex_fetches`; its exact byte count is reflected.
Each descriptor is 48 bytes:

| Offset | Type | Meaning |
|---:|---|---|
| 0 | u32 | Base offset in the bound host byte heap |
| 4 | u32 | Stream byte length |
| 8 | u32 | Vertex stride in bytes |
| 12 | u32 | Attribute offset in bytes |
| 16 | u32 | Format ID |
| 20 | u32 | Signed integer components, 0/1 |
| 24 | u32 | Integer instead of normalized components, 0/1 |
| 28 | u32 | Endian mode: none=0, 8-in-16=1, 8-in-32=2, 16-in-32=3 |
| 32 | i32 | Power-of-two exponent adjustment |
| 36 | 3 u32 | First word bit 0 swaps declaration BGRA to RGBA; remaining bits/words zero |

M6 resolves the per-draw fetch descriptors from the captured declaration/fetch
constants and reflection. Original asset shaders commonly contain placeholder
format/stride fields; those must be supplied by the captured declaration.
Instruction word offsets/strides in reflection are multiplied by four when
forming byte descriptors. Descriptor bases are host heap offsets, never guest
addresses. Byte mirrors must be padded to a four-byte boundary for aligned
loads. Invalid format or out-of-stream vertex reads produce `(0,0,0,1)`.
Nonzero formats fixed by the microcode are specialized to keep palette fetches
small; their descriptor format must match. A mismatch also returns the default
value. Format-zero declaration placeholders continue to use the dynamic format
in their fetch descriptor.

Supported Xenos format IDs are 2 (8), 6 (8x4), 7 (10:10:10:2), 16 (11:11:10),
17 (10:11:11), 25/26 (16x2/4), 31/32 (half x2/4), 33/34/35 (32-bit integer
x1/2/4), 36/37/38 (float x1/2/4), and 57 (float x3). Descriptor IDs 64/65
adapt DEC3N/UDEC3 as 10-bit XYZ with W=1. Signed/unsigned integer and normalized
variants share the descriptor flags. Missing components are zero, W is one.
Integer conversion explicitly rounds to nearest even. Normalized division may
differ from the CPU reference by at most one ULP. Half/float NaNs are compared
by class; other half/float outputs and integer conversions are compared by bits.

Existing translator bindings are retained for constants and texture heaps:
VS b0/space4, PS b1/space4, shared b2/space4, legacy palette b3/space4 and loop
constants b4/space4; texture heaps t0/spaces0–2 and samplers s0/space3.
The existing SPIR-V common header uses physical buffer addresses in push
constants for VS/PS/shared constants. These are **host GPU addresses** supplied
by M6 per draw, never values stored in the cache. Integer loop uploads use the
legacy `LoopConstants` buffer layout. The live VS option adds float2 screen-space scale at byte 320, u32 z-flip at
328, PA_CL_VTE_CNTL at 332 and float2 screen-space offset at 336 in shared constants.
Vertex-format bits 8/9 restore homogeneous XY/Z; bit 10 distinguishes W from reciprocal W.
Zero scale keeps clip-space XY; nonzero scale maps pixel XY relative to the guest
viewport origin, preserving W. The z flip follows the vendor half-pixel epilogue.
Stock D3D12 orders viewport depth bounds and sets this flag for inverted ranges.
The live PS option uses a stage-local uint alpha comparison at byte 320
(NEVER/LESS/EQUAL/LEQUAL/GREATER/NOTEQUAL/GEQUAL/ALWAYS = 0..7). It compares
against the alpha reference at byte 308 when specialization bit 2 is enabled.
Shared bool bits are VS 0..15 and PS 16..31, even with separate stage CBVs.
Translator version 9 retains L3's 768-byte shared upload, fixes the live texture
exponent scalar splat and accepts filter fields on texture-weight queries.
Sixteen float4 records at byte 352 (c22 through c37) contain each stage-local
texture slot's logical width, logical height, exponent multiplier and raw
component swizzle. Texture offsets and denormalized coordinates use these guest
dimensions even when the resolved host image is scaled. Constants selected by
the swizzle keep their zero/one values when applying the exponent.
PS byte 608 (c38) contains four color-target exponent multipliers, applied
after alpha testing and before export. Resolve's independent signed exponent
comes from flags bits 26..31; it does not automatically undo the surface bias.
Shared constants retain the vendor's
half-pixel/clip-plane/alpha/descriptor-index layout; no title aspect patches
are included.

Vertex texture reflection retains hardware fetch slots 16..31; their CTAB
sampler names and shared descriptor-index fields use stage-local slots 0..15
(subtract 16). Supply the vertex stage's descriptor indices in its shared
constants binding; do not use hardware slot 16 as a shared-table offset, where
it would overlap another table. Normalized 2D explicit-LOD vertex sampling,
including predicated `setTexLOD`, is supported. Other vertex fetch modes in
this path are rejected. Memory exports eA/eM remain unsupported: this ABI has
no writable-memory target, format conversion or writeback/coherency contract.

Pixel loop IDs 16..31 are reflected as hardware integer slots; their unpacked
`int4(count, start, signed_step, unused)` values use stage-local entries 0..15
in b4/space4. Structured pixel loops preserve count, aL start/step and predicated
breaks; repeat/unstructured pixel loops are rejected. The newly supported 1D
programs use height-one 2D texture views in the existing 2D heap, preserving
unnormalized coordinates, half-texel offsets and explicit LOD for their 1D and
companion 2D fetches. Other explicit texture modes remain outside this adapter.

## Wire format (version 2)

All integers are little endian. Arrays begin with a u32 count. There are no
native structs, padding, pointers, source paths, guest addresses or timestamps
in the file. Records are append-only after initialization; the whole file is
rebuilt if any header or record is invalid, outdated, truncated or corrupt.

The 40-byte header is:

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 8 | ASCII `SFRSHC01` |
| 8 | 4 | Wire version, 2 (reads version 1) |
| 12 | 4 | Translator/adapters version |
| 16 | 8 | DXC fingerprint |
| 24 | 4 | Supported options mask, 15 |
| 28 | 4 | Reserved, zero |
| 32 | 8 | xxHash64 of bytes 0–31, seed 0 |

DXC fingerprint is xxHash64 of `dxcompiler.dll`, seeded by `(major<<32)|minor`,
then xxHash64 of `dxil.dll` seeded by that result. This invalidates the cache
when the actual compiler or validator changes, even with identical version
numbers. Bump `translator_version` for any output/reflection/ABI change.
The current translator/adapters version is 9. Wire version 2 permits an empty
SPIR-V payload for DXIL-only consumers. Compatible version-1 dual-format caches
load without translation; their header is upgraded in place before appending.
Older executables cannot read version 2 and will rebuild it.

Every record starts with u32 payload length, u32 reserved=0, and u64 xxHash64
of its payload, seed 0. A payload contains, in order:

1. Key hash (u64), stage (u32: VS=0, PS=1), options (u32), translator version
   (u32), DXIL byte length (u32), SPIR-V byte length (u32).
2. Float, integer and boolean range arrays: each entry is `(first, count)`.
3. Vertex-fetch array: eleven words per entry, in `VertexFetch` declaration
   order. Offset and exponent use signed two's-complement i32.
4. Texture slot array, then sampler slot array (u32 entries).
5. Interpolator array: `(index, usage, usage_index, register_index)`, four u32.
6. Fetch descriptor byte count (u32).
7. DXIL bytes, then SPIR-V bytes.

Bounds, counts, register limits, stages, versions, options and binary magic
are checked in addition to checksums. A later dual-format record may upgrade
an earlier DXIL-only key; all other duplicate records are rejected. Dual-format
consumers compile missing SPIR-V entries lazily, retaining other valid records.
DXIL-only readers accept both kinds of records. Cache
records are capped at 64 MiB and the cache file at 2 GiB. A complete record is
flushed before publishing success. A failed append rolls the file back to its
previous length and reports an I/O error. A crash can leave a partial record;
the next open rebuilds rather than trusting the valid prefix. Timing samples
are runtime-only and zero for disk hits.

## Asset extraction and verification

`ShaderAssets` (`src/shaders/asset_index.h`) scans asset files, including
extensionless containers. XCTD files (`0FF512ED`) are decoded offline, including
raw payloads and 20/32-bit block-size tables. Framed LZX streams use the existing
libmspack decoder. The fingerprint-checked XEX is decoded with XenonUtils, so
embedded shaders are included. Asset inputs remain read-only. Malformed
candidates or decompression failures identify their source; random four-byte
markers with invalid reserved header words are ignored. Decompressed assets
are capped at 512 MiB per file. The standalone diagnostic extraction/prewarm
CLIs were removed during handoff cleanup; these library APIs and their tests remain.

Build `shader_test`, `raw_fetch_test`, and `shader_equivalence_test`. CTest includes synthetic validator/cache/concurrency/LZX
tests and the D3D12 WARP decoder test. Run `raw_fetch_test --hardware` for the
hardware check. `shader_equivalence_test <old shaders.pack>` compares the
input-layout path, then reproduces each differing old record using test-only
old header/epilogue adapters. A difference is explained only if this control
reproduces the original DXIL exactly. Game data stays in ignored build output.

## Live loading and translation budget

Live mode uses `shader-cache/live.cache` relative to the process working
directory. `CORE_SHADER_CACHE` overrides that path; an explicitly empty value
disables persistence. Startup preparation uses the shader asset index and
pipeline manifest when available (see Live PSO preparation below).

Live keys use VS/PS options 9 and alpha-test PS options 13.
Live D3D12 registration also selects `ShaderFormats::dxil`; this path does not invoke
the SPIR-V compiler on a miss. Other ShaderLibrary callers retain the default
dual-format policy. A normal M7
options-1 cache does not contain those keys. Live registration uses the existing
validated M7 key lookup: a disk hit returns owned DXIL and reflection without
HLSL translation or DXC; only missing keys translate on the compiler worker.
Only one writer may open a cache at a time.
The legacy ABI-12 `shaders.pack` is an input-layout/old-epilogue cache; its DXIL
cannot be substituted for live raw-fetch programs. Translator version 7 retains
version 6's live PS alpha comparison and adds the VTE vertex-format/origin/W fix.
Version 8 adds the L3 texture-dimension/export extensions described above.
Older caches rebuild; refresh the live prewarm before another readiness measurement.

The game recorder plans vertex inputs with `reflect_vertex_fetches`, which only
validates and decodes microcode. It never emits HLSL or waits for compilation.
L4B defaults to no compilation-readiness wait (`CORE_LIVE_PSO_WAIT_MS=0`; a cumulative per-frame budget can be set). A GP run without the manifest showed 91 of 93 2 ms waits expiring anyway.
A pending shader, draw PSO or resolve-blit PSO skips that operation after the
budget expires; its job remains queued and draw-demanded PSOs take priority.
`CORE_LIVE_PSO_POLICY=wait` retains complete rendering, and WARP, deterministic
and tap devices force that policy unless a test explicitly sets `Options::pso_wait`.
`CORE_LIVE_L4B=none` restores the round-1 two-lane, blocking paths. Readiness
waits, skipped operations, library hits/misses, compilation time and coverage
holes have separate counters. Registration still reuses variant futures by
complete ShaderKey; shutdown drains workers before releasing bytecode or roots.

`ShaderLibrary::cached(key)` is cache-only and non-blocking. It returns the shared
immutable DXIL/reflection result for a successfully completed entry, including
an in-process completion; absent, pending and failed entries return null. It
never validates a microcode argument, translates, invokes DXC, or waits for a
pending entry. Its map lookup is protected by the existing library mutex.

## Live PSO preparation (L4B)

Shader compilation produces DXIL and reflection. PSO keys also depend on
runtime render state. Record coverage routes with
`CORE_LIVE_PSO_RECORD=<path>`, then use the `pso_manifest` tool:

```powershell
pso_manifest merge pipeline-cache/local/shipped.manifest route-a.txt route-b.txt pipeline-cache/live.manifest
pso_manifest diff old.manifest pipeline-cache/local/shipped.manifest
pso_manifest list pipeline-cache/local/shipped.manifest
```

The merge accepts v1/v2/v3 binary manifests and recorder/player gap logs, unions
sanitized keys and phase tags, and writes v3 with generation `max(inputs)+1`.
Game-derived manifests are private inputs, not delivered source. CMake copies
existing files beside `core` when configured with
`CORE_PIPELINE_CACHE_INPUT_DIR` pointing to the private directory (for example,
the absolute path to ignored `pipeline-cache/local`). Reconfigure after changing
the available files. `CORE_PSO_MANIFEST_SHIPPED` overrides its read-only default,
`<exe>/pipeline-cache/shipped.manifest`. `CORE_PSO_MANIFEST` overrides the local
union, default `pipeline-cache/live.manifest` relative to the working directory.
The local union is saved every flush interval and on shutdown, without replacing
the shipped input. Empty path settings disable those files.

Before the backend releases guest startup, `Device::prepare()` loads the union
and instantiates its draw/copy PSOs. A single shader lane translates only missing
manifest ShaderKeys when the positional game-directory argument supplies
`Options::asset_root`; `CORE_LIVE_BOOT_TRANSLATE=0` disables that fallback. Asset
extraction remains read-only. Prepare DXIL offline for a short PSO-only first
boot: scanning and translating a fresh asset tree can take minutes. The window
shows preparing-shaders progress, pumps messages, and restores its previous
title afterwards. WARP/deterministic preparation omits the title and boot logs.
A timeout (`CORE_LIVE_BOOT_TIMEOUT_S`, 600 seconds) leaves remaining work queued.

`CORE_PSO_LIBRARY` defaults to `pipeline-cache/live.psolib`; `off` disables it (an empty value cannot be set on Windows; it deletes the variable). `off` also disables `CORE_PSO_MANIFEST`, `CORE_PSO_MANIFEST_SHIPPED`, `CORE_PSO_GAP_FILE` and `CORE_LIVE_PSO_RECORD`.
Supported devices use a versioned D3D12 pipeline library, matched against the
translator, DXC fingerprint, serialized roots, built-in DXIL, dynamic bias and
adapter/driver identity. Invalid or oversized blobs rebuild. A newer manifest
loads existing PSOs and compiles its delta. Unsupported libraries log and fall
back to worker compilation. Serialization runs after boot, every
`CORE_LIVE_PSOLIB_FLUSH_S` (30) seconds when dirty, and after shutdown drainage.
Replacement uses a flushed temporary file and atomic Windows replacement.

Built-in rectangle/copy/debug DXIL is cached under `<CORE_SHADER_CACHE>.builtins/`
with source/profile/entry hashes, translator/DXC versions and checksums. This
avoids repeating built-in DXC work on a warm launch. Empty `CORE_SHADER_CACHE`
disables this cache too. These generated files and PSO library blobs are never
shipped in the repository.

The PSO pool uses `CORE_LIVE_PSO_WORKERS` (hardware threads minus one, clamped
1..11) during boot, above normal priority. After boot only
`CORE_LIVE_PSO_WORKERS_PLAY` (3, clamped 1..11) workers take jobs, below normal
priority. Excess workers retire after their active job; their thread handles are
joined at shutdown without making the render thread wait during the transition.
The shader lane stays single-flight.
`CORE_LIVE_PSO_WAIT_MS` sets the cumulative frame budget (2 ms, 0 disables waits).
`CORE_LIVE_PSO_LOG=1` emits names and stable descriptor/DXIL hashes.
`CORE_LIVE_PSO_TEST_DELAY_MS` injects worker compilation delay for tests only.

Every newly encountered key absent from the startup union is counted/logged
once per process. The default player gap file,
`<exe>/send_this_file_to_knuckles.txt`, deduplicates against its existing keys and
flushes each append. Its per-process header contains only translator/generation
and adapter vendor/device IDs. `CORE_PSO_GAP_FILE` overrides the path; empty
disables it. The recorder emits each encountered key once even if it was
precompiled. Both logs are merge-tool inputs; a partial final crash append is
ignored. No user name, path or timestamp is written in either format.

`CORE_LIVE_L4B` accepts `all`, `none`, or a comma list of
`library,manifest,boot,workers,policy,async_blit`; unknown switches fail.
See `src/live/pso_manifest.h` and `tests/test_pso_manifest.py` for the format
and synthetic checks; historical performance evidence remains in git history.

`shader_equivalence_test --translation-budget` translates every source in a
supplied private pack with live options (9, and 13 for PS), prints per-key times
and the same distribution, and requires each stage's largest instruction program
to translate in less than 50 ms. It calls no DXC or GPU device. CMake always
registers `shader_translation_budget`; `SFR_SHADER_PACK` defaults to empty and
missing private inputs report a skip. An optional private decoded image and
case selection add a larger supported embedded pixel program.
`SFR_PRIVATE_SHADER_CASES` points to the ignored local selector file; missing
requested private inputs report skip status 77. The case's game-derived hash,
file offset and exact extents are omitted from source delivery. Larger
embedded VS programs still fail the existing emitter preconditions; this timing
test does not invent semantics for them.
The normal equivalence and DXIL validator
tests remain separate. No game bytes or precompiled outputs are added to tests.

`shader_translation_text` compares complete HLSL byte for byte over the same
corpus. Its second executable uses the current translator with only the old
in-place replacement routine restored. It covers options 0/1/9/13 (13 for PS),
both with and without specialization, including the optional embedded PS.
Neither executable calls DXC in this mode. The production routine copies
unchanged spans and replacements forward, taking time proportional to input
plus output for the fixed patterns, rather than moving the suffix per match.
The synthetic shader tests also check replacement edge cases against the old
routine and require a 1 MiB, one-million-match expansion to finish within 1 s.
