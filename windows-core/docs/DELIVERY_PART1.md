# Source handoff cleanup, part 1

Later handoff cleanup: the development reports, evidence files, diagnostic tools
and their dedicated tests listed below were subsequently removed from the
working tree and remain in git history. Their historical names and commands
are retained as audit records, not current links or runnable instructions.

Scope: findings 1, 2, 9, 10, 11 and 12 of the delivery audit, checked against
`deliver-clean` at `f2f82e115078a2ac0f159d84e7379ee3d003794e` (from `grain-gate`).
No commits, history changes, downloads, installs, Ninja invocations, game runs,
Xenia runs or windowed tests were performed. Changes are confined to this
worktree. External source and support libraries were read-only.

## Changes and audit corrections

- Replaced the three translated shadow excerpts with independently authored,
  compilable synthetic shaders. Their consumer retains positive and negative
  matching, exact edits, register reuse, diagnostics and rounding coverage.
  The other shader reference headers are existing host implementation ports,
  not translated game excerpts; their attribution remains in `THIRD_PARTY.md`.
- Replaced game achievement strings with synthetic XDBF/XEX test records.
  Parser, localization and enumerator checks now run without private inputs.
  Shader reports describe behavior rather than reproduce translated statements.
- Expanded the third-party ledger, preserved author names/emails, described
  the disassembler's GPL-2.0-or-later and embedded GPL-1.0-or-later notices,
  and added seven missing license texts. Nested components beyond the audit's
  examples are included. No Kinect is documented as observed behavior only;
  no code or data was copied from it.
- Removed literal machine paths and the local Windows username from first-party
  build defaults, source comments and reports. Historical report paths are
  labeled placeholders. Real third-party author credit is retained. Absolute
  paths deliberately used as synthetic path-validation inputs remain in tests.
- The audit overstated the silence of two private-image checks: they printed
  a skip message, then returned overall success. They now have separate CTest
  entries with skip status 77. The previously conditional corpus checks are
  always listed. Synthetic tests remain separate, and malformed supplied
  inputs fail. External benchmark procedures are identified as historical,
  local-only procedures.
- Replaced the roughly 10.5 MB raw boot log with a 786-byte historical result
  summary. This does not assert that a new boot run was performed.

Runtime implementation, diagnostics, launcher argument/settings logic and
rendering behavior were not changed. The only runtime-source edit is a
provenance comment in `src/live/menu_camera.h`. Build input selection is now
portable: `CORE_IMAGE_DIR` defaults to `private/image`, while `build.ps1`
sets `build/prepared/image` for its prepared inputs. Developers can override
that path explicitly. `SFR_DXC_DLL`, `CORE_PATCH_FILE`, `CORE_ACH_IMAGE_DIR`,
`SFR_SHADER_PACK` and `SFR_SHADER_IMAGE` no longer default to a local machine.
LLVM is found on `PATH`, with `LLVM_BIN` available for developer setup.
Game preparation requires `--xex`; patch import/generation requires
`--patch-file`. Patch reports retain the source filename and content hash,
not its absolute directory.

## Game-derived preload metadata: owner decision

Current decision: **deliver the preload files**, for a first start that compiles
every pipeline at the boot progress bar. `pipeline-cache/shipped.manifest`,
`shader-assets.index` and `boot2-order.log` are tracked again. They hold keys,
locations, sizes and hashes, not shader programs or textures. The manifest must be
regenerated from the final build before delivery. The tests kept their synthetic
fixtures. `CORE_PIPELINE_CACHE_INPUT_DIR` overrides the source directory. The
sections below describe the earlier decision and the path without these files.

Earlier decision: **do not deliver the game-derived preload files**. Part 2 removes
`pipeline-cache/shader-assets.index`, `pipeline-cache/shipped.manifest` and
`pipeline-cache/boot2-order.log` from the source tree and removes their ignore
exceptions. Developers can explicitly supply private copies from an ignored
directory. CMake does not package any by default, and the tests no longer
depend on these game records. Additional derived documentation inventories
and private-corpus test selectors were found and removed from delivered text;
the full scope and the explicitly excluded runtime classifiers are below.

The former omission summary was incomplete: an absent index causes a scan only
when the asset lookup is requested. With no local manifest either, there are
no boot recipes requesting shader sources, and no boot order enabling the
all-assets pass. A completely fresh run therefore does **not** automatically
scan or precompile all guest shaders at boot. The ordered account below
supersedes that earlier inference. Runtime code and behavior with supplied
files remain unchanged.

## Provenance decisions still open

`THIRD_PARTY.md` records repositories, available revisions, original files,
licenses and port status. It explicitly distinguishes evidence from unknowns:

- Expand the recorded input-binding revision `62275815f8` to its complete
  immutable ID; it is unavailable in the permitted local clones.
- Establish the original preparation-screen port revision. The ledger records
  the available reference snapshot, not a guessed original revision.
- Establish shareable/public provenance for the local codex snapshot
  `74283e987782df7b35ae3ca97269d975e6923094`, which has no configured public remote.
- The avatar pin is retained from the existing pinned source documentation;
  its object was unavailable for an independent local check. Decide whether
  that evidence suffices or verify it independently before delivery.

The compatibility hash for a game image is not proof of its original-disc
provenance. Separately supplied patches and DXC/DXIL binaries still need their
own provenance and distribution notices. None were imported by this cleanup.

## Verification

All C++ work below used direct `clang-cl` at Windows BelowNormal priority,
`CORE_GUEST=0`, C++20, `/MT` and `/O2`; no guest bodies were linked. The authorized
generated header was read only for the `main.cpp` compile. Some shader/UI/L4E
support libraries were reused read-only; current UI sources were recompiled
where an old support library had an incompatible interface.

| Files / checks | Result |
| --- | --- |
| `tests/shaders/shadow_gate_test.cpp` | Compiled and linked; all 14 setting/parser invocations passed. An explicitly missing corpus returns 77. |
| `tests/shaders/reference/shadow_cuff.hlsl`, `shadow_single.hlsl`, `shadow_plain.hlsl` | All compiled headlessly to DXIL; no GPU execution. |
| `tests/achievements_test.cpp` | Compiled and linked; synthetic parser/store/enumerator checks passed. |
| `tests/content_files_test.cpp` | Compiled and linked with fresh support sources; profiles 0 and 1 passed. |
| `tests/achievement_ui_test.cpp` | Compiled and linked; `--logic-only` passed. |
| `tests/live_l4e_test.cpp` | Compiled and linked; CPU checks passed. |
| `tests/shaders/equivalence_test.cpp` | Compiled and linked; missing and malformed input paths checked. |
| All changed private-input executables | Empty/missing inputs printed SKIP and returned 77; present malformed inputs returned failure. The Python comparison driver propagated 77 from the actual equivalence executable. |
| `src/live/menu_camera.h` via `tests/live_menu_camera_test.cpp` | Direct compile/link and CPU test passed. |
| `src/main.cpp`, `src/shaders/dxc.cpp` | Compile-only checks passed with the new portable/empty macro defaults; these source files are unchanged. |
| `python -m unittest discover -s tests -p test_*.py -v` | 95 tests, success with 3 explicit skips (private hook inputs and the separately built manifest tool). |
| `python -m unittest discover -s tests/patches -p test_*.py -v` | 16 tests passed, including source-directory sanitization and generation orchestration. |
| `python -m unittest discover -s tests/shaders -p test_*.py -v` | 7 tests passed, including five comparison-driver checks. |
| Build/configuration syntax | PowerShell parsing, JSON parsing and `cmake --list-presets` passed. |
| Source hygiene | Hook ABI guard, license-text checks, metadata extent checks, machine-path scan and `git diff --check` passed. |

Commands, response files, objects and logs are under ignored
`build/delivery-checks/`, including `shaders/` and `private-tests/`. They are
local verification artifacts, not source-delivery inputs.

## Files not verified through a full build

No changed C++ translation unit or shader fixture is left uncompiled. The
following build-driving files were reviewed or syntax/unit checked, but their
complete generation/build workflows were not executed:

- `CMakeLists.txt`
- `src/shaders/CMakeLists.txt`
- `CMakePresets.json`
- `scripts/build.ps1`
- `scripts/env.ps1` (environment initialization was exercised)
- `scripts/prepare.py`
- `scripts/check_capture_stores.py`
- `tools/patches/generate.py`
- `tools/patches/import_patches.py`

In particular, the generated CMake build graph, new always-built translation
baseline target and CTest registration were not verified by a Ninja build.
Direct object/link checks are not a substitute for that integration check.
The changed Python test files were executed as interpreted tests, not built.
Documentation and license files have no build step; the complete changed-file
inventory below identifies them individually.

No private game-image/corpus correctness check, GPU/window test, game run,
release binary/PDB path inspection, archive packaging check or history cleanup
was performed. Older history and ignored artifacts remain outside this cleanup.
Other audit findings remain out of scope; this report is not whole-product
release approval.

## Changed-file verification inventory

| File | Verification category |
| --- | --- |
| `CMakeLists.txt` | Syntax/review or unit checks; full build workflow not run (listed above) |
| `CMakePresets.json` | Syntax/review or unit checks; full build workflow not run (listed above) |
| `README.md` | Documentation/license/data-format review; no build step |
| `THIRD_PARTY.md` | Documentation/license/data-format review; no build step |
| `docs/ACH1_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/ACH2_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/B5_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/BOOT1_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/BOOT2_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/BOOT_LOG.txt` | Documentation/license/data-format review; no build step |
| `docs/BUILD_NINJA.md` | Documentation/license/data-format review; no build step |
| `docs/DELIVERY_PART1.md` | Documentation/license/data-format review; no build step |
| `docs/L3_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/L4C_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/L4D_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/L4E_ANALYSIS.json` | Documentation/license/data-format review; no build step |
| `docs/L4E_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/L4_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/LOADGATE_TA_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/LOADHOOK1_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/LOOP_MEMFAST_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/M14_STATUS.md` | Documentation/license/data-format review; no build step |
| `docs/M7_STATUS.md` | Documentation/license/data-format review; no build step |
| `docs/MERGE_M14_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/MOVIE1_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/MYDATA_ACH_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/PATCHES_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/PHOTO_AUDIT.md` | Documentation/license/data-format review; no build step |
| `docs/PHOTO_MODE_ROUND2.md` | Documentation/license/data-format review; no build step |
| `docs/PHOTO_MODE_ROUND3.md` | Documentation/license/data-format review; no build step |
| `docs/PHOTO_RING_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/PLAY1_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/PSO1_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/RSIZE1_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH5_MEASUREMENTS.json` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH6A10_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH6A11_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH6A12_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH6A4_CHECKS.txt` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH6A4_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH6A5_CHECKS.txt` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH6A5_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH6A6_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH6A7_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH6A8_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH6A9_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH6A_CHECKS.txt` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH6A_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH6B1_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S1_BATCH6B2_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S1_SCHED_FIX_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S1_STATUS.md` | Documentation/license/data-format review; no build step |
| `docs/S2_A1B_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S2_A1_STATUS.md` | Documentation/license/data-format review; no build step |
| `docs/S2_B1_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S2_B2_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S2_B3_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S2_B4_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S2_C1_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S2_CONTRACT.md` | Documentation/license/data-format review; no build step |
| `docs/S2_D1_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S2_HOOKS.md` | Documentation/license/data-format review; no build step |
| `docs/S2_I1_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S2_SHADER_USE.md` | Documentation/license/data-format review; no build step |
| `docs/S5B_P1_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S5B_P2_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/S5B_P3_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/SAVE1_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/SHADER_CACHE.md` | Documentation/license/data-format review; no build step |
| `docs/SHADER_SPECKS_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/SMOOTH_LOAD_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/TEX1_REPORT.md` | Documentation/license/data-format review; no build step |
| `docs/XMA_A_REPORT.md` | Documentation/license/data-format review; no build step |
| `scripts/build.ps1` | Syntax/review or unit checks; full build workflow not run (listed above) |
| `scripts/check_capture_stores.py` | Syntax/review or unit checks; full build workflow not run (listed above) |
| `scripts/env.ps1` | Syntax/review or unit checks; full build workflow not run (listed above) |
| `scripts/prepare.py` | Syntax/review or unit checks; full build workflow not run (listed above) |
| `src/live/menu_camera.h` | Direct clang-cl consumer compile/link and CPU test |
| `src/shaders/CMakeLists.txt` | Syntax/review or unit checks; full build workflow not run (listed above) |
| `tests/achievement_ui_test.cpp` | Direct clang-cl compile and link; headless checks as listed above |
| `tests/achievements_test.cpp` | Direct clang-cl compile and link; headless checks as listed above |
| `tests/content_files_test.cpp` | Direct clang-cl compile and link; headless checks as listed above |
| `tests/live_l4e_test.cpp` | Direct clang-cl compile and link; headless checks as listed above |
| `tests/patches/test_generation.py` | Python unit tests passed |
| `tests/patches/test_import.py` | Python unit tests passed |
| `tests/shaders/compare_translation.py` | Python unit tests passed |
| `tests/shaders/equivalence_test.cpp` | Direct clang-cl compile and link; headless checks as listed above |
| `tests/shaders/reference/shadow_cuff.hlsl` | Headless DXIL compilation |
| `tests/shaders/reference/shadow_plain.hlsl` | Headless DXIL compilation |
| `tests/shaders/reference/shadow_single.hlsl` | Headless DXIL compilation |
| `tests/shaders/shadow_gate_test.cpp` | Direct clang-cl compile and link; headless checks as listed above |
| `tests/shaders/test_compare_translation.py` | Python unit tests passed |
| `thirdparty/XenonRecomp/thirdparty/disasm/COPYING` | Documentation/license/data-format review; no build step |
| `thirdparty/XenonRecomp/thirdparty/fmt/support/LICENSE-MIT` | Documentation/license/data-format review; no build step |
| `thirdparty/XenonRecomp/thirdparty/fmt/support/LICENSE-RUST-MIT` | Documentation/license/data-format review; no build step |
| `thirdparty/XenonRecomp/thirdparty/libmspack/cabextract/COPYING.GPL` | Documentation/license/data-format review; no build step |
| `thirdparty/XenonRecomp/thirdparty/libmspack/cabextract/COPYING.LIB` | Documentation/license/data-format review; no build step |
| `thirdparty/XenonRecomp/thirdparty/libmspack/libmspack/test/COPYING` | Documentation/license/data-format review; no build step |
| `thirdparty/XenonRecomp/thirdparty/tomlplusplus/vendor/LICENSE_1_0.txt` | Documentation/license/data-format review; no build step |
| `tools/patches/generate.py` | Syntax/review or unit checks; full build workflow not run (listed above) |
| `tools/patches/import_patches.py` | Syntax/review or unit checks; full build workflow not run (listed above) |

## Part 2: source handoff without preload data (2026-11-05)

This follow-up applies the owner's decision above. No runtime source,
diagnostics, launcher argument/settings implementation, rendering behavior,
or git history was changed. No commit, download, install, Ninja, game, Xenia
or windowed program was run.

### Inventory and changes

The audit used the tracked-file inventory and searches for manifest/index
magic, recorder rows, hash/offset tables and all preload-file consumers. It
inspected first-party fixtures, reports, JSON summaries, build packaging and
private-corpus checks rather than stopping at the supplied filenames.

| Location | Result |
| --- | --- |
| `pipeline-cache/shader-assets.index`, `shipped.manifest`, `boot2-order.log` | Deleted from the delivered source tree; their ignore exceptions are removed. Existing copies were preserved byte-for-byte in ignored `pipeline-cache/local/`, with hashes compared before removing the old locations. |
| `CMakeLists.txt` | `CORE_PIPELINE_CACHE_INPUT_DIR` defaults to empty. Only explicitly supplied, existing files are copied beside `core`/`live_replay`; no default dependency or copy command references the deleted files. |
| `docs/M7_STATUS.md`, `docs/S2_SHADER_USE.md`, `docs/S2_C1_REPORT.md` | Removed bulk shader hash/stage/options/decoded-image-offset ledgers, including duplicate inventories. Aggregate historical counts and explanations remain. |
| `tests/live_boot2_test.cpp` | Generates independent order and v3 manifest fixtures. Covers disk decoding, draw/copy membership, exact order, head filtering, split/rejection behavior and boot with all metadata absent. The optional local-order consistency check remains; missing private inputs skip with 77. |
| `tests/test_pso_manifest.py` | Independent v1/v2 wire fixtures exercise v3 upgrade, generation/phase preservation, roundtrips and checksum rejection. Checksums were computed from invented records using bundled xxHash. The old real-file test could skip when the file was already v3; both legacy readers now run. |
| `tests/shaders/shader_test.cpp`, `equivalence_test.cpp`, new `private_shader_cases.h` | Removed nine real gap-case selectors and one budget-case selector, including its exact extents. Private selections are local inputs; missing requested inputs skip, malformed selections fail. Independent parser/bounds fixtures and existing synthetic translation/index/cache checks remain. |
| `src/shaders/CMakeLists.txt` | Registers the optional gap corpus separately with skip code 77. |
| `tests/test_scripts.py` | The capture-classifier comparison no longer reads a delivered documentation ledger. It requires an explicit private inventory and reports a skip when absent; supplied bad inventories still fail. |
| `docs/L1_REPORT.md`, `docs/SHADER_CACHE.md`, `tests/shaders/test_ps_id.py` | Removed duplicated corpus fingerprints from explanations and replaced parser-test hash labels with invented values. |

The remaining JSON reports contain aggregate performance/count results and
artifact provenance fingerprints, not reusable shader/PSO inventories. Shader
fixture headers construct synthetic containers rather than embed captured
arrays. Historical aggregate evidence remains for the decision below.

**Scope boundary:** this does not claim that every game-specific identifier is
gone. `src/capture/shader_use.h` retains its 64-key capture-diagnostic classifier;
`src/live/photo_probe.h` and `src/shaders/shadow_gate.h` retain shader-specific
rendering/diagnostic classification and corresponding behavioral tests.
Removing these would change diagnostics/rendering expressly excluded by the
owner. Small historical diagnostic traces and semantic references also remain
outside the removed portable inventories. No classifier replacement was made.

### Using locally generated data

Keep private files under an ignored directory, for example
`pipeline-cache/local/`. To package them beside a developer executable,
configure the existing build with:

```powershell
$metadata = (Resolve-Path pipeline-cache/local).Path
cmake --preset core "-DCORE_PIPELINE_CACHE_INPUT_DIR=$metadata"
```

This opts into the existing post-link copies. Missing individual files are
omitted at configuration time; reconfigure after adding/removing inputs.
Turning the option off does not erase previously copied files or local caches
in an old build directory. Use fresh output/cache directories to measure the
no-metadata case. Private build outputs are not source-delivery artifacts.

The existing runtime overrides also work without copying or rebuilding:

```powershell
$metadata = (Resolve-Path pipeline-cache/local).Path
$env:CORE_SHADER_ASSET_INDEX_SHIPPED = "$metadata/shader-assets.index"
$env:CORE_PSO_MANIFEST_SHIPPED = "$metadata/shipped.manifest"
$env:CORE_BOOT2_ORDER = "$metadata/boot2-order.log"
```

Writable outputs retain their existing defaults: local index
`shader-cache/assets.index`, logical DXIL cache base `shader-cache/live.cache`,
and local manifest `pipeline-cache/live.manifest`. With the default shadow
gate, actual shader and adapter-library filenames acquire
`.shadow-gate-eps-v2`: for example `shader-cache/live.cache.shadow-gate-eps-v2`
and `pipeline-cache/live.psolib.shadow-gate-eps-v2`. Built-in shaders use
`shader-cache/live.cache.builtins/`. Existing `CORE_SHADER_ASSET_INDEX_LOCAL`,
`CORE_SHADER_CACHE`, `CORE_PSO_MANIFEST`, `CORE_PSO_LIBRARY` and
`CORE_LIVE_PSO_RECORD` overrides still work. Working-directory-relative and
executable-relative paths retain their previous semantics; absolute overrides
are preferable for measurements. Repository `shader-cache/`, `pipeline-cache/`
data, `private/` and `build/` are ignored.

Existing tools generate private data from the developer's own inputs:

```text
shader_asset_index <own-asset-root> <private-dir>/shader-assets.index
pso_manifest merge <private-dir>/shipped.manifest <own-recorder-log> ...
python tools/boot2_order.py <own-recorder-log> <private-dir>/boot2-order.log --err <same-run-stderr>
```

An index can be built statically; manifest/order generation needs observed
pipeline state and first-use timing. The order tool needs a recorded race and
movie timing from that run, either stderr or `--movie-frame`. Store the index
outside the scanned asset root: the fingerprint includes every regular file's
name and size.

For optional shader regressions, the **test-only** environment variable
`SFR_PRIVATE_SHADER_CASES` selects a private text file. Rows contain decimal
decoded-image offset, hexadecimal hash without a prefix, and role `loop`,
`pixel`, `vertex` or `budget`. Budget rows additionally contain decimal
container and instruction byte counts; `#` introduces comment lines. The gap
test requires two loop, five other pixel and two vertex cases; the optional
budget image requires one budget case. Existing selectors were preserved in
`pipeline-cache/local/shader-cases.txt`. Run `shader_test <own-decoded-image>`
or supply `SFR_SHADER_IMAGE`/`SFR_SHADER_PACK` for CTest as before. The default
synthetic suite needs none of these. Missing requested inputs return 77;
malformed files and identity/extent mismatches fail. Developers can still run
`live_boot2_test <private-dir>/boot2-order.log` to check order/manifest membership.

The optional Python classifier/inventory comparison uses
`SFR_PRIVATE_SHADER_USE` to select the former shader-use table format. Its
existing local input was preserved at `pipeline-cache/local/shader-use.md`.
Without that private inventory it explicitly skips; supplying it still checks
category counts and exact membership against the unchanged classifier.

### Exact first-run sequence without the files

Assumptions: default live D3D12 settings, valid user-supplied game/assets and
compiler DLLs, no local manifest, shader/built-in cache or PSO library, and none
of the three optional preload files. This is a code trace, not a new game run
or timing measurement.

1. Normal game-image loading proceeds (`src/main.cpp`, `src/live/backend.cpp`).
   Device initialization compiles the host presentation shaders and creates
   their pipeline. The preparation screen is available before raw-renderer
   construction (`Device::Impl` in `src/live/device.cpp`).
2. `Programs` opens an empty local DXIL library. `load_manifests` in
   `src/live/raw_draw.cpp` checks existence before reading; absent shipped and
   local files leave an empty recipe set, and absent order leaves no
   `BootOrder`. Auxiliary boot work compiles the host rectangle geometry and
   copy shaders, opens/creates the adapter library, and creates host MSAA
   seed/depth-resolve pipelines when that mode needs them. These are host
   implementation shaders, not a guest inventory.
3. `RawDraw::prepare` selects zero recorded guest pipelines.
   `boot2_everything()` requires an order, so the all-assets branch calling
   `asset_shader_keys` is **not taken**. There is no eager recursive shader-file
   listing, decompression or scan in this clean case. Boot waits for auxiliary
   work and can save an empty manifest; it compiles no guest draw/copy catalog.
4. `start_warm` has no loaded recipes to enqueue. No necessary tail arms the
   movie-skip hold, and no full-coverage background shader pass starts. Merely
   omitting the index does not generate a replacement index here.
5. During guest execution, shader-observer events supply bytes directly to
   `Programs::add`. New vertex option-9 and pixel option-9/13 variants are
   queued. `ShaderLibrary::get` validates, translates HLSL, compiles DXIL,
   shares duplicate work and persists successful results. Workers use the
   existing scheduling/priority policy. Sources come from observed guest
   registrations, not the optional asset index.
6. Actual draws/copies supply complete state. Shader pairs/options, topology,
   attachments, blend/raster/depth/stencil state, samples and bias form the
   pipeline keys. Once shaders are ready, new keys try the local library then
   driver `CreateGraphicsPipelineState`, storing the result. `observe` records
   keys/phases; manifests save on the normal periodic flush (default 30 seconds)
   and shutdown. The startup loaded manifest remains this session's scheduling
   catalog; observing a key does not invent advance coverage of future scenes.
7. Course gates can only prepare recipes in that loaded catalog. On the fresh
   run it is empty, so gates cannot hide unseen course-specific compilation.
   Successful local recording/caching helps later starts and covered routes,
   subject to normal cache invalidation.

**Visible delay:** boot still pays host auxiliary setup. At first encounters,
default `CORE_LIVE_PSO_POLICY=skip` with zero wait omits a draw/copy whose
shader/PSO is unfinished rather than blocking on its future. `PresentHold`
normally repeats the last complete or preparation image outside races, and
while pipeline loading is active. The preparation screen, movie/menu or
loading image can therefore appear frozen. Its default continuous hold limit
is 10 seconds, after which partial frames are allowed. Active races without a
loading hold can show missing elements/pop-in, while worker compilation can
contend with gameplay CPU work. The existing wait policy instead blocks the
render path at first-use shader/PSO/copy futures. These are distinct effects;
absence is not itself an error or a guarantee of a blocking per-draw stall.
Evidence: `RawDraw::Impl::await_compile`, `src/live/l4b.h`,
`src/live/smooth_load.h::PresentHold`, and the device's hold decision.

If a **local/private manifest exists**, its selected boot recipes are prepared.
An uncached required shader can invoke `Programs::source`. `ShaderAssets`
recursively lists all regular files/sizes, tries the configured shipped then
local index, and falls back to scanning every regular file, including
extensionless files. Supported XCTD/XEX payloads are unpacked; aligned
candidates are validated, hashed and deduplicated, and a local index is written
if configured. Later indexed lookups use offsets, per-container identity checks
and packed-file memoization; stale/corrupt content retains its rejection/rescan
behavior. Nonboot manifest recipes may warm in background. Without order, the
all-assets/everything branch remains disabled. With all private files supplied,
the previous behavior remains, including the default whole-set boot wait.

Absence produces no manifest error, rejected-index error or failed order parse.
The existing informational `BOOT2 order missing ... (boot waits for the whole
boot subset)` notice remains, as does `reason=no index` if a scan is requested.
Neither is an error; diagnostics were deliberately left unchanged.

### Options to reduce first-run stalls: decision only

None of these runtime changes was implemented. Near-zero demand compilation
requires translated shader variants **and compiled driver PSOs** to be ready
before first visible use. Complete pipeline recipes must first be discovered
and passed to the driver. An index supplies neither compiled code nor complete
render-state combinations.

| Option | Existing support / required work | Estimated cost and remaining limit |
| --- | --- | --- |
| Generate only the index locally | Existing `shader_asset_index` scans owned assets and verifies output. Small first-start integration. | Historical scans roughly 32–91 seconds; one indexed open 152 ms. Removes later source-search cost but warms no DXIL/PSOs, so cannot alone make first play nearly stall-free. |
| Prepare all discoverable shader variants before gameplay | Existing `shader_prewarm --live` extracts containers and builds vertex 9 / pixel 9+13 DXIL/reflection. Needs automatic progress, cancellation and completion handling. | Plan for tens of seconds to several minutes, hardware/corpus dependent; complete current live-mode cost is unmeasured. Modest-to-medium integration. Driver PSO combinations and unsupported/unseen cases remain. Separate index/prewarm tools scan twice today; integrated extraction could do both once. |
| Background scan/precompile during title/movie/menus | `ShaderLibrary::prewarm` returns a future; worker caps, priorities and progress machinery exist. A whole-asset pass must actually be scheduled without a manifest. | Medium integration; roughly the same CPU/I/O work as upfront preparation, longer elapsed under play caps. Helps scenes reached after sufficient lead time, not early misses. `boot2.h` records movie-time compilation visibly hurting smoothness and the owner's move to wait before the movie. Still no complete PSO discovery. |
| Private local capture/training pass, then prepare its recipes | Existing recorder, manifest merge, boot-order tool and adapter library reuse observed runtime state. | Low engineering for manual use; high work/coverage burden for an automatic route runner. Costs route traversal plus compilation. One historical eight-course record reached its eighth load around 64 minutes, illustrating that coverage can dominate cost, not predicting an automated run. Only covered routes/states become close to demand-compile-free. |
| Derive material/render recipes statically from owned files | Needs new authored extraction/state logic beyond the container scanner. Pipeline construction uses live pairing, attachments and register-dependent fields. | Large, uncertain engineering. No evidence of complete static recipe derivation, so no defensible time/coverage estimate. Brute-force combinations grow rapidly and include invalid states. Faithful local state rehearsal becomes the training-pass option. |
| Prepare known recipes at first-start/course loading screens | Existing boot preparation, `enqueue_phase` and course gates consume a private catalog. | Modest scheduling work once recipes exist; moves cost into visible preparation/loading. Current gates already help known recipes. They cannot discover missing recipes or remove their first-ever cost. |

Pipeline libraries remain tied to a compatible adapter/driver and
compiler/translator identity (`src/live/pso_library.cpp`). Keeping local caches
helps subsequent runs but does not remove initial work or make another
machine's driver blob portable.

Cost evidence, all historical and **not rerun here**:

- `BOOT2_REPORT.md`: standalone scan 83.3 seconds; index open
  152 ms; write/open/all reads under 0.9 seconds. One tool run, explicitly not
  a controlled game benchmark.
- `LOADHOOK1_REPORT.md`: older functional cold run with a
  manifest, 32.324-second scan plus 11.416-second boot-subset translation on
  11 lanes, about 44.3-second boot. Not a complete current no-manifest run.
- `M7_STATUS.md`: older incomplete dual-format corpus, 40–45-second
  scans and about 607/146-second post-scan work with one/six workers; DXIL
  median about 87–101 ms, p99 about 1.6–2.3 seconds. Shared hardware and old
  variants prevent treating these as current live-only predictions.
- `S2_C1_REPORT.md`: later dual-format run, 90.846-second scan
  plus 267.477-second prewarm, with unsupported entries and concurrent work.
- `PSO_CALIB_REPORT.md`: course traversal timing supports
  the coverage-cost warning, not complete coverage or automation performance.

The lowest-effort candidate is upfront local shader preparation plus local
recording/caching. Closing the PSO gap before first-ever gameplay needs a
trustworthy recipe-discovery or rehearsal strategy. No option here is
demonstrated to make a completely unprepared run stall-free.

### Part 2 verification and limits

Artifacts/logs are ignored under `build/delivery-part2/`,
`build/delivery-part2-tests/` and `build/delivery-checks/part2-shader-cases/`.
C++ used direct `clang-cl`, C++20, `/O2 /MT`, `CORE_GUEST=0`, Windows BelowNormal
priority, and read-only unchanged support libraries. No guest bodies linked.

| Check | Result |
| --- | --- |
| CMake configure/generate with empty and explicit private metadata inputs | Both passed with the NMake generator. Generated `live_replay` rules have no metadata dependency/copy by default and all three private copies when opted in. No project build was invoked. |
| Current `src/live/raw_draw.cpp` | Fresh direct compile passed; source unchanged. Its object and a fresh manifest object were linked ahead of reused support libraries for the absence regression. |
| `live_boot2_test` | Direct compile/link and complete headless run passed, including five WARP overlays and the absent-metadata case: zero selected guest pipelines, no necessary hold, empty phase status, no index generated, saved manifest empty. Captured stderr contained the benign missing-order notice and no error/discard/scan messages. |
| Optional local boot-order input | Independent valid pair passed; missing pair returned 77; malformed order and missing manifest membership failed. |
| Manifest tool / Python suite | Tool directly compiled; four tests passed, including both independent legacy formats and v3 upgrades. |
| `shader_test` | Direct compile/link and full synthetic run passed: selector parser/bounds, translation, raw/packed asset scan, missing-index fallback/local reuse, stale/corrupt rejection, single-flight, prewarm and cache behavior. |
| `shader_equivalence_test` and private selection paths | Direct compile/link passed; missing selector/input paths returned 77; malformed rows and supplied out-of-image selectors failed in both callers. No private game corpus was run. |
| Parser-label tests | Both Python pixel-ID tests passed. |
| Broader Python suite | 95 tests, successful with four explicit skips (two private hook checks, the separately supplied manifest executable, and the private shader-use inventory). The manifest tool's four tests ran separately with its executable. |
| Private shader-use comparison | Missing input skipped; the preserved local inventory passed; a supplied malformed inventory failed. |
| Source hygiene | `git diff --check` and ignore checks passed; no changes under runtime diagnostics, launcher/settings or rendering sources. |

The Python suites used an ignored harness with inherited directory
ACLs: ordinary Python `tempfile` mode-0700 directories were inaccessible to the
sandbox token. The tracked tests still use standard `tempfile`; no product or
repository permissions workaround was added.

The changed CMake files were configured and their generated rules inspected,
but **no Ninja build, full guest compilation/link, real executable post-link
packaging, full CTest suite, game run, or cold/warm gameplay measurement was
performed**. Direct compilation and headless checks do not establish complete
build integration or actual first-run visual smoothness. Runtime estimates
above are historical evidence plus code-based inference, not new benchmarks.
