# Source handoff cleanup, part 2

Later handoff cleanup: the development reports, evidence files, diagnostic tools
and their dedicated tests listed below were subsequently removed from the
working tree and remain in git history. Their historical names and commands
are retained as audit records, not current links or runnable instructions.

Date: 2026-12-03. Scope: portable paths and the post-2026-11-05 content
follow-up to [DELIVERY_PART1.md](DELIVERY_PART1.md), checked against
`time-pacing` at `85358ac`. No commits, stashes, resets, branch switches,
downloads, installs or game runs were performed. Source edits are confined
to this worktree. The operator game runner was not invoked.

## Changes and audit corrections

- Removed machine-specific paths from 20 historical reports. Repository
  outputs use repo-relative paths; `<repo>` means the local worktree root.
  Other `<...>` inputs identify historical, operator-supplied files or tools,
  not delivered files. Each affected report states this convention.
- Compile examples use `clang-cl` on `PATH` and the VS x64 developer-shell
  header environment rather than a particular LLVM/VS/SDK installation.
- `tools/logic_rate_run.ps1` now requires explicit `-Seed`, `-Image`,
  `-Assets` and `-CacheSource` paths. `-CacheSource` contains the
  `shader-cache/` and `pipeline-cache/` directories used to seed the existing
  worktree-local warm cache. All 17 documented launch commands were updated.
  Executable/route confinement, output locations, cache reuse, environment
  restoration and process-ownership handling retain their existing behavior.
- `tests/test_logic_trace.py` takes raw original guest sources from
  `CORE_LOGIC_TRACE_RAW` and generated comparison sources from the existing
  `CORE_LOGIC_RATE_GENERATED`. Without private inputs, its five private
  checks explicitly skip; its independent generation check still runs.
  These are unittest skips inside the mixed Python suite, not a new CTest
  private-image executable. Part 1's status-77 private-image checks remain.
- Added Kinect provenance to `THIRD_PARTY.md`, including the supplied
  v0.10.37 / `fcf9b77` source, authors, 25 unchanged source files, three
  lightly adapted headers, this core's `nui_skeleton.h`, and its own
  `src/nui_kinect.cpp` bridge semantics. Corrected the sensor README's
  blanket claim that all imported files were unchanged. The No Kinect
  Patch remains behavior-only; no code or data from it was copied.

`docs/HANDOFF.md` and `docs/UPSTREAM_PARITY.md` contain no matching machine
paths and were left unchanged. Runtime code, game behavior,
rendering, build configuration and delivered preload files were not changed.

## Post-November-5 content audit

The inventory came from `git log --since=2026-11-05`, including same-day
work and merge history: 301 existing first-party tracked files. Current
contents and changes after the part-1 cleanup commit `f4bf9d8` were examined
for translated shader excerpts, copied game text, binary assets/save data,
private logs and identifying paths/names/emails. Audit search inventories
are local artifacts under ignored `build/delivery-part2/`.

| Content | Finding / disposition |
| --- | --- |
| Shader fixtures and shader-related tests/docs | The three synthetic HLSL files from part 1 are unchanged since that cleanup. Later shader-test changes select optional private corpora and exercise synthetic containers; no new translated game shader excerpt was found. Host presentation/overlay/resolve shaders remain host implementation code. |
| Logic-rate / trace fixtures | Generated arithmetic/control-flow fixtures use independent test contexts, memory and invented values. Private original bodies are read only when explicitly supplied, not embedded as full guest bodies. PC/mnemonic contracts, hashes and guest-address hook comments remain as diagnostic/adaptation evidence. |
| Five logic-rate CSV ledgers and associated reports | Static instruction/owner analysis and aggregate census classifications; no game asset payload or full raw per-call run log. Historical measurements and small semantic evidence remain under part 1's scope conventions. |
| Game data / preload metadata | No new image, texture, save, recording or shader-program payload was found. `pipeline-cache/shader-assets.index`, `shipped.manifest` and `boot2-order.log` remain intentionally tracked under the latest explicit owner decision in part 1. These derived keys/locations/sizes/hashes/order records are not synthetic fixtures. They still need regeneration from the final build before delivery; this cleanup did not regenerate them. |
| Logs | The tracked boot log remains part 1's sanitized summary. Other scan matches are schema examples, synthetic test output or existing bounded historical evidence; no newly added bulk private log required removal. Local verification logs are ignored. |
| Names / usernames / emails | No new non-credit personal identifier was found. Upstream author/repository names, retained copyright/license attribution and historical co-author trailers remain legitimate credits. The save-profile identifier in the Grand Prix report is the core's existing default owner, also documented and tested elsewhere. Machine directory names were removed with the paths. |

No further content replacement or file deletion was required by this audit.
Part 1's unresolved source-revision/provenance questions remain open; this
follow-up does not claim to resolve them or certify separately supplied
private inputs. No external clone comparison or new network provenance
verification was performed; the Kinect entry records the supplied provenance
and the existing U-0.10.37 immutable revision.

## Machine-path scan and retained matches

```text
git grep -nIE '[A-Z]:[\/]' -- . ':!thirdparty'
```

Baseline: **78 matching lines**. Final: **11 matching lines**, all retained
intentionally below. **Unresolved machine-specific paths: 0.** The broad
expression also matches virtual guest drive suffixes and hexadecimal labels.
No matching path occurs in the protected handoff/parity documents.

| Retained file / lines | Count | Reason |
| --- | --- | --- |
| `tests/content_files_test.cpp:185` | 1 | Synthetic mixed-case guest save-drive resolution input. |
| `tests/guest_files_test.cpp:17,20` | 2 | Guest virtual-drive normalization and deliberately invalid synthetic host-path rejection. |
| `tests/live_pso1_test.cpp:28` | 1 | Guest virtual-drive path in an isolated state test. |
| `tests/live_title_stats_test.cpp:8,9,10` | 3 | Invented screenshot path used only as title-notice text and expected output. |
| `tests/logic_trace_test.cpp:28` | 1 | Invented Windows path validating the trace-setting parser. |
| `tests/test_logic_rate_audit2_visual.py:24` | 1 | Hexadecimal branch label followed by an escaped newline; not a path. |
| `tests/test_logic_rate_round4.py:296,300` | 2 | Hexadecimal branch label followed by an escaped newline; not a path. |

## Verification

Verification results below record the requested build attempt and completed
CTest run. All artifacts/logs are ignored under `build/delivery-part2/`.

| Check | Result |
| --- | --- |
| PowerShell runner syntax and fixtures | Passed. Rates 1-4, rejection of unsupported rates, required explicit input binding, actual pre-launch seed/cache copying with synthetic files, route/trace checks and exit/log draining. No process or game was launched by the fixture. |
| `python tests/test_logic_trace.py -v` | 6 tests: 1 passed, 5 explicit private-input skips. |
| `python -m unittest discover -s tests -p test_*.py -v` | 173 tests, successful with 13 explicit skips. Rerun with temporary files directed inside the worktree. |
| `cmake --build build/l-off` | Did not complete. With `CMAKE_BUILD_PARALLEL_LEVEL=2`, CMake PID **47552** stayed at `[0/2] Re-checking globbed directories...` for more than five minutes. Stopped this CMake process at about 5m47s; no surviving descendant was found in a process snapshot afterward. The initial tree-stop request was access-denied; stopping only the known CMake PID succeeded. No unrelated process was stopped. The symptom matches the existing restricted-runner Ninja issue documented in `BUILD_NINJA.md`; its underlying cause was not independently re-diagnosed here. No configuration or executor workaround was applied. |
| `ctest --test-dir build/l-off -j2` | Completed, exit **8**: **163 passed, 19 failed, 0 skipped, 182 total**. Excluding the known flaky timing test: **163 passed, 18 failed**. Total wall time: 576.89 sec. Results use the existing build artifacts and generated test graph; the stalled build did not regenerate them. This cannot establish current full-build integration. Failure groups are listed below. |
| `live_smooth_time_warp` (known flaky) | Failed in 6.74 seconds at the `percentile(off,0.9)<2.0` timing assertion in the requested CTest run; reported separately from the other tests. No retry was used to replace this result. |
| Source hygiene | `git diff --check`, scope/protected-file and branch/HEAD checks, all 17 documented runner-call checks and repeated tracked path scan passed. Final scan retained the 11 intentional lines listed above. |

### CTest failure evidence

The build did not refresh the executable artifacts or generated test graph.
The following failures are recorded without changing unrelated runtime/tests
or applying a repository permissions workaround:

| Tests | Count | Observed failure / limit |
| --- | --- | --- |
| `pso_manifest_tool`, `boot2_order_tool`, `live_l4b_warp`, `live_l4b_warp_l4c_all`, `live_l4b_warp_l4c_none` | 5 | Python `tempfile` directory access/cleanup raises `PermissionError: [WinError 5]` under the restricted runner, even with TEMP/TMP directed inside this worktree. Part 1 documents the same inherited-ACL issue. |
| `shader_shadow_gate_unset`, `shader_shadow_gate_off`, `shader_shadow_gate_on`, `shader_shadow_gate_0`, `shader_shadow_gate_1`, `shader_shadow_gate_lit`, `shader_shadow_gate_view_s`, `shader_shadow_gate_view_gate`, `shader_shadow_gate_view_base`, `shader_shadow_gate_view_normal`, `shader_shadow_gate_view_nosample`, `shader_shadow_gate_view_light`, `shader_shadow_gate_view_add` | 13 | Existing executable reports `unrelated real comparison intact`, an assertion message absent from the current synthetic-fixture source (`tests/shaders/shadow_gate_test.cpp`). This is evidence that the executable is stale; the blocked build prevents current-source validation through CTest. |
| `live_smooth_time_warp` | 1 | Known flaky timing check, separately reported above. |

## Changed-file verification inventory

| File | Verification category |
| --- | --- |
| `THIRD_PARTY.md` | Documentation / provenance / path review; no build step |
| `docs/LOGIC_RATE_AUDIT2.md` | Documentation / provenance / path review; no build step |
| `docs/LOGIC_RATE_INVENTORY.md` | Documentation / provenance / path review; no build step |
| `docs/LOGIC_RATE_MIXED.md` | Documentation / provenance / path review; no build step |
| `docs/LOGIC_RATE_NEXT.md` | Documentation / provenance / path review; no build step |
| `docs/LOGIC_RATE_ROUND3.md` | Documentation / provenance / path review; no build step |
| `docs/LOGIC_RATE_ROUND4.md` | Documentation / provenance / path review; no build step |
| `docs/LOGIC_RATE_ROUND6.md` | Documentation / provenance / path review; no build step |
| `docs/LOGIC_RATE_TELEMETRY.md` | Documentation / provenance / path review; no build step |
| `docs/LOGIC_RATE_X34.md` | Documentation / provenance / path review; no build step |
| `docs/S2_A1B_REPORT.md` | Documentation / provenance / path review; no build step |
| `docs/S2_A1_STATUS.md` | Documentation / provenance / path review; no build step |
| `docs/S2_B1_REPORT.md` | Documentation / provenance / path review; no build step |
| `docs/func_census.md` | Documentation / provenance / path review; no build step |
| `docs/logic_rate_audit2_course_notes.md` | Documentation / provenance / path review; no build step |
| `docs/logic_rate_audit2_riders_notes.md` | Documentation / provenance / path review; no build step |
| `docs/logic_rate_audit2_visual_notes.md` | Documentation / provenance / path review; no build step |
| `docs/logic_rate_clock_evidence.md` | Documentation / provenance / path review; no build step |
| `docs/round4-compare-gp.md` | Documentation / provenance / path review; no build step |
| `docs/round4-guest-evidence.md` | Documentation / provenance / path review; no build step |
| `docs/round4-trace-evidence.md` | Documentation / provenance / path review; no build step |
| `src/kinect/README.md` | Documentation / provenance / path review; no build step |
| `tests/test_logic_rate_runner.ps1` | PowerShell AST / binding / synthetic input-copy / existing runner fixture checks |
| `tests/test_logic_trace.py` | Python execution: 1 passed, 5 explicit skips; included in the 173-test suite |
| `tools/logic_rate_run.ps1` | PowerShell AST / binding / synthetic input-copy / existing runner fixture checks |
| `docs/DELIVERY_PART2.md` | Documentation / provenance / path review; no build step |

## Limits

No game run, race replay, operator runner launch, real Kinect check, private
original-image/guest correctness validation, packaging run or preload
regeneration was performed. This is a source cleanup and content audit,
not whole-product release approval.
