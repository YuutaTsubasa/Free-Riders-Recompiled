# Third-party sources and port provenance

The host core and its analysis tools are distributed under GNU GPL version 3;
see `COPYING` (inside the parent repository, its root `COPYING`) and each file's SPDX notice. Third-party files retain
their own notices, authors, email addresses and license terms. A parent
project's license does not replace the licenses of its nested dependencies.

## Vendored components

Paths below are relative to `thirdparty/XenonRecomp/thirdparty/`, except for
the explicitly named parent directories. Revisions identify the delivered
source snapshots. Inside the parent repository, where `thirdparty/` is not
included, the same XenonRecomp revision comes from the parent's
`scripts/bootstrap.py` (`config/dependencies.lock.json`) in `../tools/XenonRecomp`.

| Component / source repository | Revision | Delivered files and license material |
| --- | --- | --- |
| [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) | `ddd128bcca99fe8bfbb99bea583c972351fa6ace` | `thirdparty/XenonRecomp/`; MIT, copyright 2025 hedge-dev and contributors; `thirdparty/XenonRecomp/LICENSE.md`. Its own source was imported unmodified; dependency notices are separate below. |
| [XenosRecomp](https://github.com/sonicnext-dev/XenosRecomp) | `fb32631ee398e46f2a113d8f9103201dbaa000b4` | Translator-only files in `src/shaders/vendor/` (inside the parent repository, its pinned `tools/XenosRecomp/XenosRecomp/` instead); MIT, copyright 2025 hedge-dev and contributors; `src/shaders/vendor/LICENSE.md`. Imported unmodified. `tools/shaders/prepare_vendor.py` adds the raw-fetch callback and changes process exits/assertions into translation errors in a generated build file. The replacement PCH, adapter and raw-fetch decoder are separate host files. |
| GNU binutils/GDB-derived PowerPC disassembler | Bundled in the XenonRecomp revision above | `disasm/`; `ppc-dis.c` has GPL-2.0-or-later notices for the disassembler and opcode table, plus an embedded GPL-1.0-or-later notice for incorporated `ppc.h` material. Copyright Free Software Foundation, Inc.; written by Ian Lance Taylor, Cygnus Support. `dis-asm.h` also credits Cygnus Support. Full GPL v2 text: `disasm/COPYING`; GPL v3: root `COPYING`. These are **not MIT files**; the existing later-version grants permit use under GPL v3. No original binutils revision was recorded. |
| [{fmt}](https://github.com/fmtlib/fmt) | `873670ba3f9e7bc77ec2c1c94b04f1f8bef77e9f` | `fmt/`; MIT with its optional embedded-object exception, Victor Zverovich and contributors; `fmt/LICENSE`. Nested support/test/documentation components are below. |
| [libmspack](https://github.com/kyz/libmspack) | `305907723a4e7ab2018e58040059ffb5e77db837` | `libmspack/libmspack/`; LGPL-2.1, Stuart Caie and retained per-file contributors; `COPYING.LIB` and the additional permissions in `README`. `mspack/lzxd.c` is built unmodified for offline XCTD extraction. Its header credits the LZX method to Jonathan Forbes and Tomi Poutanen, adapted by Microsoft. Nested cabextract and GNU support/test files are below. |
| [SIMDe](https://github.com/simd-everywhere/simde-no-tests) | `a532a12ca9bbdc5e6547eb602e6256b71a5377d4` | `simde/`; MIT, Evan Nemerson and per-file contributors; `simde/COPYING`. CC0 helper headers are listed below. |
| [tiny-AES-c](https://github.com/kokke/tiny-AES-c) | `23856752fbd139da0b8ca6e471a13d5bcc99a08d` | `tiny-AES-c/`; Unlicense/public-domain dedication and fallback permission; `tiny-AES-c/unlicense.txt`. |
| [TinySHA1](https://github.com/mohaps/TinySHA1) | Bundled in the XenonRecomp revision above | `TinySHA1/TinySHA1.hpp`; ISC-style permission, copyright 2012-22 SAURAV MOHAPATRA `<mohaps@gmail.com>`; full notice embedded. The header records a basis in `boost::uuid::details` and modifications for Xenia. No separate TinySHA1/Xenia revision was recorded. |
| [toml++](https://github.com/marzer/tomlplusplus) | `c4369ae1d8955cae20c4ab40b9813ef4b60e48be` | `tomlplusplus/`; MIT, Mark Gillard `<mark.gillard@outlook.com.au>`; `tomlplusplus/LICENSE`. Its two vendored test headers have separate licenses below. |
| [xxHash](https://github.com/Cyan4973/xxHash) | `2bf8313b934633b2a5b7e8fd239645b85e10c852` | `xxHash/`; library BSD-2-Clause, Yann Collet; `xxHash/LICENSE`. CLI and some tests/build files are GPL-2.0-or-later, with text in `xxHash/cli/COPYING`. Benchmark helpers retain their BSD/GPL choice and Yann Collet/Facebook notices in `tests/bench/LICENSE`; collision tests retain `tests/collisions/LICENSE`. |

These nested components are shipped even when their parent project's tests
or maintenance tools are not built. Their source notices remain intact.
Unless a version is stated, the containing revision above pins the delivered
copy; an independent original revision is not claimed.

| Nested component / source | Delivered location | License and attribution |
| --- | --- | --- |
| [Catch2 2.13.10](https://github.com/catchorg/Catch2) | `tomlplusplus/vendor/catch.hpp` | Boost Software License 1.0; copyright 2022 Two Blue Cubes Ltd.; full text in `tomlplusplus/vendor/LICENSE_1_0.txt`. |
| [nlohmann/json 3.10.5](https://github.com/nlohmann/json) | `tomlplusplus/vendor/json.hpp` | MIT; copyright 2013-2022 Niels Lohmann; full notice embedded. |
| [docopt 0.6.1](https://github.com/docopt/docopt) | `fmt/support/docopt.py` | MIT; copyright 2013 Vladimir Keleshev, `vladimir@keleshev.com`; full grant in `fmt/support/LICENSE-MIT`. |
| [GoogleTest and GoogleMock](https://github.com/google/googletest) | `fmt/test/gtest/gtest/` and `fmt/test/gtest/gmock/` | BSD-3-Clause; Google Inc. and contributors. Full notices are embedded in `gtest.h`, `gmock.h` and the combined `gmock-gtest-all.cc`; each file's original year and notice are retained. |
| [Rust printable-character generator](https://github.com/rust-lang/rust) | `fmt/support/printable.py`, based on `library/core/src/unicode/printable.py` | MIT, Rust project contributors. The source header identifies the Rust file and MIT license but does not pin a Rust revision. Full MIT grant: `fmt/support/LICENSE-RUST-MIT`, reproduced from the locally installed Rust distribution; this ledger supplies the origin attribution. The adapted script is pinned by the fmt revision. |
| [cmake-snips](https://github.com/jtojnar/cmake-snips) | `fmt/support/cmake/JoinPaths.cmake` | MIT OR CC0-1.0, copyright 2020 Jan Tojnar; the retained header additionally permits distribution under the containing project's terms. This copy is distributed with fmt's MIT text in `fmt/LICENSE`. |
| Python formatting documentation | `fmt/doc/syntax.md` | The fmt README records that the grammar derives from Python's string documentation. PSF and earlier Python terms/credits are retained in `fmt/doc/python-license.txt`. |
| [Dragonbox algorithm](https://github.com/jk-jeon/dragonbox) | `fmt/include/fmt/format-inl.h` | fmt's implementation credits the Dragonbox algorithm; the delivered implementation carries fmt's license. This does not claim a separate imported Dragonbox source snapshot. |
| [Hedley](https://github.com/nemequ/hedley), [Portable Snippets](https://github.com/nemequ/portable-snippets), SIMDe portability helpers | `simde/hedley.h`, `debug-trap.h`, `check.h`, `simde-align.h`, `simde-arch.h`, `simde-detect-clang.h` | CC0-1.0; Evan Nemerson `<evan@nemerson.com>` and retained contributors. Each header includes its dedication and license reference; Hedley identifies version 16. |
| cabextract | `libmspack/cabextract/` | GPL-2.0-or-later; Stuart Caie `<kyzer@cabextract.org.uk>` and per-file contributors. Full text: `cabextract/COPYING.GPL`. |
| GNU fnmatch and getopt support | `libmspack/cabextract/fnmatch.c`, `fnmatch_.h`, `getopt.c`, `getopt.h`, `getopt1.c` | Free Software Foundation, Inc.; fnmatch is GPL-2.0-or-later (`cabextract/COPYING.GPL`), getopt is LGPL-2.0-or-later. `cabextract/COPYING.LIB` supplies LGPL v2.1 under that later-version option. Original author/email notices remain in source. |
| GNU C Library-derived MD5 test helper | `libmspack/libmspack/test/md5.c`, `md5.h` | GPL-2.0-or-later; Free Software Foundation, Inc.; implementation credits Ulrich Drepper `<drepper@gnu.ai.mit.edu>`. Full text: `libmspack/libmspack/test/COPYING`. |

DXC/DXIL binaries are not vendored here. A separately packaged compiler pair
needs the notices from that particular distribution; this source ledger does
not license or certify an external binary package.

## Free Riders source ports

The source repository is
[YuutaTsubasa/Free-Riders-Recompiled](https://github.com/YuutaTsubasa/Free-Riders-Recompiled)
unless a row identifies the historical local codex fork. That fork has no
remote configured; its repository ancestry is Free Riders Recompiled, but
no public URL for its local revision is asserted.

| Source ID | Immutable revision / evidence |
| --- | --- |
| U-0.10.37 | `fcf9b77c5111152520621fa4a77e409d2d94ef1c`; verified in the permitted read-only upstream clone. |
| U-menu | `49fb08dad1ec46b9b5093231ed55a14c32d3166c`; expands the original `49fb08d` attribution in that clone. |
| U-avatar | `e330fc420d97363a55c74ec7daed737789adfe28`; historically recorded for the avatar import stubs (`src/avatar_imports.inc`). That newer object is unavailable in the local upstream clone, so it was not fetched or independently rechecked during this cleanup. |
| U-preparation-reference | `6408ac095aa1361c4f042e8a49cd47eea853192d`; current revision of the read-only source clone named by the original BOOT1 brief. This is a verifiable reference snapshot, **not proof of the exact revision used for the original port**, which the port did not record. |
| U-input | Original attribution `62275815f8`; the complete commit ID is unavailable in the permitted local clones. Preserve this reference; obtain its full ID before claiming a fully verified immutable provenance record. |
| O-codex | `74283e987782df7b35ae3ca97269d975e6923094`; verified historical local Free Riders Recompiled codex fork. No public remote configured. |

"Adapted" records an existing code port with local changes. "Semantic port"
records behavior implemented in the host's own structures; it does not claim
a verbatim copy. This cleanup copies no new upstream implementation. The
upstream project license is GPL v3 (`COPYING`); current local files with
`GPL-3.0-or-later` or `GPL-3.0-only` notices retain those notices. This table
does not replace a more specific per-file license grant.

| Local files / functionality | Source ID and original files | License / port status |
| --- | --- | --- |
| `src/shaders/legacy/{shader_inputs,loop_constants,vertex_palette}.{h,cpp}` | O-codex; matching files under `src/` | GPL v3; copied into the legacy directory with original comments retained. |
| `tests/shaders/reference/resolution_shader_source.h` | O-codex; `src/resolution_shader_source.h` | GPL v3; existing host-authored shader reference source port. Aspect/resolution adapters are not linked into `sfr_shaders`. |
| Analysis scripts, generation configuration, `tools/xex_image.cpp`, `tools/xex_image.h` | O-codex; analysis/configuration counterparts and `src/xex_image.cpp`, `src/xex_image.h` | GPL v3; historical copies with local integration changes and retained headers. Critical-section layout, allocation conventions and clock frequency are semantic ports from that fork's runtime. |
| `scripts/register_locals.py`, `tests/test_register_locals.py` | U-0.10.37; corresponding register-local analysis script/tests | GPL v3; adapted analysis code. Existing comments retained; upstream files have no separate per-file copyright notice. |
| `src/guest_device.cpp`, `src/graphics_hooks.cpp`: device layout, original default-table validation, CreateDevice/Reset | U-0.10.37; `src/guest_graphics.cpp`, `src/guest_graphics_hooks.cpp` | GPL v3; semantic port. This device port did not include the upstream renderer, aspect logic or page-protection guards. |
| `src/guest_files.cpp` | U-0.10.37; `src/guest_files.cpp`, `src/asset_files.cpp`, `src/ansi_string.cpp`, `src/guest_async_files.cpp` | GPL v3; observable ABI, path/string handling and async completion semantics adapted to local guest memory and file services. |
| `src/nui_input.cpp` | U-0.10.37; `src/nui_skeleton.cpp`, `src/nui_race.cpp`, `src/nui_speech.cpp` | GPL v3; adapted skeleton/race/speech semantics with local input and detector changes. Behavior-only No Kinect observations are separately recorded below. |
| `src/nui_hooks.cpp` | U-0.10.37; `src/nui_hooks.cpp`, `src/nui_race_hooks.cpp`, `src/nui_speech.cpp`, `src/diagnostic_main.cpp`, `src/nui_player_routing.h`, `src/game_patches.cpp` | GPL v3; adapted input/hook/worker/image-stream behavior and player routing, with local input, memory validation and timing integration. Source references to `docs/race-controls.md` and `docs/two-players.md` explain semantics. |
| `src/kinect/` sensor module | U-0.10.37 (Free-Riders-Recompiled v0.10.37, `fcf9b77`); corresponding files under upstream `src/` | GPL-3.0; mainly written by **knuckleslee**, with parts by **YuutaTsubasa**. 25 source files are unchanged. Three files are lightly adapted: `pause_gesture.h` includes this core's `nui_skeleton.h`; `window_placement.h` finds this core's window class `SFRCoreLiveL0`; `camera_debug.h` retains only skeleton drawing. `nui_skeleton.h` was written for this core and is not an upstream copy. |
| `src/nui_kinect.cpp` | U-0.10.37; `src/nui_hooks.cpp` for bridge semantics | GPL-3.0; this core's own Kinect bridge, following upstream behavior in local runtime structures. The sensor module and this bridge are distinct from the behavior-only No Kinect Patch observations below. |
| `src/race_progress.h`, race progress integration in `src/runtime.cpp` | O-codex; `src/race_gameplay_progress.h`, `src/race_gameplay_progress_hooks.cpp` | GPL v3; adapted countdown/racing observer and hook semantics; integrated with local solo input. |
| Instruction/module/memory/video/vector services, including vector and page-query behavior in `src/runtime.cpp` | U-0.10.37 and O-codex; runtime sources, including `src/vector_compare_bounds.cpp`, `src/vector_unpack.h`, `src/image_protection.cpp` | GPL v3; semantic ports. Page-protection implementation, diagnostic permit, watch-fault and spin implementations were not ported. |
| `src/live/preparation_screen.h` | U-preparation-reference; `src/native_presentation.cpp`: `glyph`, `glyph_rectangles`, `NativePresentation::preparation_progress`, `finish_preparation` | GPL v3; historical permitted code port of the font/screen, adapted to local presentation. Original revision was not recorded; reference snapshot and limitation are explicit above. |
| `src/live/menu_camera.h`, menu projection hooks in `src/graphics_hooks.cpp` | U-menu; `src/game_patches.cpp` | GPL v3; semantic port credited to **knuckleslee**. Local changes lower the aspect threshold and integrate projection/call-site handling with the host renderer. |
| `src/avatar_imports.inc`, its import bindings and tests | U-avatar; `src/diagnostic_main.cpp`: six `XamAvatar*` imports | GPL v3; semantic port for the offline, no-model profile, integrated with local validated memory and event services. This does not port the avatar model loader or renderer. |
| `src/input_bindings.h`, `src/input_bindings.cpp` | U-input; matching `src/input_bindings.h`, `src/input_bindings.cpp`; `src/launcher_settings.cpp`, `src/native_input.cpp` for configuration semantics | GPL-3.0-only per local file notices; adapted keyboard actions/names, 1P defaults and parse/format semantics. Comments retained. Pad remapping, 2P bindings and implicit alternate keys were not included. Full source commit ID still needs confirmation. |

The unresolved U-input full revision, U-preparation original revision and
O-codex public provenance must not be replaced with guessed upstream commits.
The local immutable O-codex snapshot is available for review; U-avatar's pinned
documentation is retained as evidence without claiming a fresh remote check.

## No Kinect Patch observations

The No Kinect Patch is CC BY-NC-ND. Existing comments in `src/nui_input.cpp`
and `src/nui_hooks.cpp` record observed behavior: reach/arm-state behavior and
the game's riding pose. These are behavior observations only. **No code or
data was copied from the No Kinect Patch.** No patch contents were read or
copied during this cleanup. This ledger grants no permission to redistribute
that patch and does not establish provenance for any separately supplied
game image or external patch file.
