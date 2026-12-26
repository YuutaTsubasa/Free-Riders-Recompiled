# Ninja build: restricted-token named-pipe failure

Date: 2026-10-29 (Asia/Taipei). Worktree:
`<worktree>`, branch `ninja-build`.

The root cause is identified, but **the normal preset build remains blocked**.
The failure is Windows named-pipe access under the managed runner's restricted
token. Following the brief's external-fix exception, no presets, toolchain,
compiler checks, system settings or Codex settings were changed. This report
records the diagnosis and required external correction, not a passing build.

## Evidence

All measurements below were made inside this worktree's managed runner.
The VS x64 environment was imported using `. ./scripts/env.ps1`; CMake found
the SDK resource compiler, LLVM manifest tool and LLVM linker. Installed
versions were CMake 4.4.3, clang-cl 23.1.2 and WinGet Ninja 1.13.2. The second
Ninja tested was the installed VS copy (1.12.1 per the supplied brief).

1. A fresh `cmake --preset tools --debug-trycompile` stopped at
   `Detecting C compiler ABI info`. CMake PID **35020** launched Ninja PID
   **24352**. Its compiler child PID **36900** exited with code **0**, verified
   through Ninja's retained process handle. The ABI object existed (6,326 bytes).
   No compiler, linker, `rc`, `mt` or `cmd` child remained under this Ninja.
   Toolhelp process snapshots were used because CIM process enumeration was
   denied by the runner. Unrelated processes were not stopped.
2. A noninvasive attachment with the installed Windows SDK `cdb.exe` showed
   Ninja's only thread waiting in this stack:

   ```text
   ntdll!NtRemoveIoCompletion+0x14
   KERNELBASE!GetQueuedCompletionStatus+0x4f
   ninja+0x36f5b
   ninja+0x31742
   ```

   Ninja's pipe handle `0x94` named
   `\Device\NamedPipe\ninja_pid24352_sp00000221275CD9F0` was still in
   **FILE_PIPE_LISTENING_STATE (2)**, queried with `NtQueryInformationFile`,
   `FilePipeLocalInformation`. It had never connected. `PeekNamedPipe` returned
   error **230**, and the completion port had no queued packet. The wait is
   for pipe connection completion, before Ninja can consume compiler output
   or proceed to linking; it is not a live compiler or manifest-tool wait.
3. A single Ninja rule running only `cmd /d /c echo ninja-probe` also timed out
   with both installed Ninjas. With `pool = console`, the echo was visible but
   Ninja still waited. This removes CMake, clang-cl, linker, resource compiler,
   manifest embedding and compilation concurrency from the reproduction.
4. A direct Win32 API reproduction in Python created a pipe with Ninja's flags,
   associated it with an I/O completion port and started `ConnectNamedPipe`.
   It returned **997 (ERROR_IO_PENDING)** as expected. Opening that same pipe
   with `CreateFileW(..., GENERIC_WRITE, ...)` returned
   **INVALID_HANDLE_VALUE / 5 (ERROR_ACCESS_DENIED)**. Even requesting only
   `FILE_WRITE_DATA` failed. `GetQueuedCompletionStatus` then timed out at
   1,000 ms with error **258 (WAIT_TIMEOUT)** and the pipe remained listening.
5. `IsTokenRestricted` returned **1**. The pipe's default DACL granted full
   access to SYSTEM, Administrators and the ordinary user SID, but only read
   access to Everyone and Anonymous. The token's restricting list contained
   two additional sandbox SIDs, the logon SID and Everyone. None had a matching
   write grant in that DACL. Restricted-token access checking therefore denied
   the client write open despite the ordinary user's full-access entry
   (derived from the measured token and ACL).
6. As a process-local control, a separate temporary pipe created with an
   explicit Everyone full-access DACL opened successfully (error **0**).
   This was a diagnostic pipe, immediately closed, not a configuration change
   or a recommended production ACL. It distinguishes the default ACL failure
   from a blanket inability to use named pipes or I/O completion ports.

The silent hang is explained by
[Ninja 1.13.2's Windows subprocess implementation](https://github.com/ninja-build/ninja/blob/v1.13.2/src/subprocess-win32.cc):
`SetupPipe` checks pipe creation and connection setup, but does not check the
client `CreateFileA` result before passing it to `DuplicateHandle`. On Windows,
the failed-open value `-1` is also the current-process pseudo-handle. A direct
API check confirmed that duplicating it succeeds and yields a process handle.
Consequently Ninja misses the original access failure and waits for a pipe
connection that never occurs. Console-pool jobs also create this pipe for
completion notification, explaining why console output does not resolve it.

## Required correction outside this repository

The sandbox launcher must arrange for named pipes created with default security
attributes to allow client write access under the same restricted token. For
example, its token default DACL can grant the appropriate sandbox restricting
identity the required pipe access. The exact launcher configuration mechanism
was not established here. Broad Everyone grants are unnecessary for a real fix;
preserve the worktree's filesystem restrictions and unrelated isolation.

An upstream Ninja error check would turn the hang into a useful error, but
would not itself grant pipe access. Changing `CMAKE_RC_COMPILER`, `CMAKE_MT`,
manifest embedding, `CMAKE_TRY_COMPILE_*`, or `-j` cannot grant that access.
Skipping ABI probes would merely move the same failure into the real build.
No compiler checks were bypassed, no alternate build executor was introduced,
and no tools were downloaded or installed.

## Bounded reproduction

From this worktree, this requires only the installed Ninja and Python, with
no VS environment and no compiler involved:

```powershell
New-Item -ItemType Directory -Force build/diagnostics | Out-Null
@'
rule echo
  command = cmd /d /c echo ninja-probe
build probe: echo
'@ | Set-Content build/diagnostics/echo.ninja
python -c "import subprocess; subprocess.run(['ninja', '-f', 'build/diagnostics/echo.ninja', '-v'], timeout=5, check=True)"
```

In this runner, Python raises `TimeoutExpired` and terminates the Ninja it
started; the echo child has already exited. Add `  pool = console` beneath
the rule's command to observe the echo while reproducing the wait. For real
configure timeouts, enumerate descendants of the newly started CMake using
Toolhelp and terminate only those PIDs, then that CMake. Do not kill processes
by executable name: other worktrees are building concurrently.

## Measured validation results

After preserving the initial probe under ignored `build/diagnostics`, both
committed presets were attempted in new, empty build directories with the VS
environment loaded. Each configure had a 10-second timeout; measured wall
times below include timeout handling and termination. They are **not successful
configure times**. Build presets already specify **4 jobs** and were unchanged.

| Command | Measured wall seconds | Result |
|---|---:|---|
| `cmake --preset tools` | 10.031356 | Timed out in C ABI probe; CMake 39008, Ninja 39136 |
| `cmake --build --preset tools` | 0.040883 | Exit 1: missing `CMakeCache.txt` |
| `cmake --preset core` | 10.044311 | Timed out in C ABI probe; CMake 41428, Ninja 33872 |
| `cmake --build --preset core` | 0.047658 | Exit 1: missing `CMakeCache.txt` |
| Echo rule, WinGet Ninja, ordinary pool | 5.011 | Timed out |
| Echo rule, WinGet Ninja, console pool | 5.019 | Printed echo, then timed out |
| Echo rule, VS Ninja, ordinary pool | 5.028 | Timed out |
| Echo rule, VS Ninja, console pool | 5.027 | Printed echo, then timed out |

Full build time is **unavailable**: neither configure completed and no full
build started. CTest was **not run** because no configured test tree exists;
an empty test discovery must not be reported as a pass. A normal, unrestricted
VS x64 developer shell was not available through this runner, so its clean
preset build remains unverified. No performance figures are guessed.

The ignored `private/generated/sources.cmake` is also absent from this new
worktree. After correcting sandbox IPC, use this worktree's normal preparation
steps and the user's supported local XEX before validating the `core` preset;
do not point its build at another worktree's mutable generated files. No
artifacts were copied from the concurrent worktrees.

After the external correction, rerun the bounded echo reproduction first,
then the README's preparation and preset commands. Time clean configure and
`cmake --build --preset core` at the existing 4 jobs, followed by
`ctest --preset core`. Passing configure, full build and CTest remain the
outstanding acceptance checks.

All writes were confined to `core-ninja`. No branches were switched, merged
or rebased. Only processes started for these diagnostics were terminated.

## Commit blocked by worktree metadata permissions

The requested commit was attempted on `ninja-build`, after verifying the
worktree root. `git add -- README.md docs/BUILD_NINJA.md` failed before staging:

```text
fatal: Unable to create '<worktree>/.git/worktrees/core-ninja/index.lock': Permission denied
```

Git stores this linked worktree's index and branch metadata under the main
repository's `.git`, outside the runner's writable `core-ninja` root. No commit
was created, and permissions were not changed. The runner would need narrowly
scoped access to the required Git metadata, or the following can be executed
from an already authorized external shell:

```powershell
Set-Location '<worktree>'
if ((git branch --show-current) -ne 'ninja-build') { throw 'Unexpected branch' }
git add -- README.md docs/BUILD_NINJA.md
if ($LASTEXITCODE) { throw 'git add failed' }
git diff --cached --check
if ($LASTEXITCODE) { throw 'Staged whitespace check failed' }
git commit -m "Document Ninja's restricted-token named-pipe stall" -m "Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>"
```
