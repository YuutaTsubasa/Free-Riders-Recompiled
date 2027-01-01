# S2 device shadow map

**Derived from static sources.** Offsets are bytes relative to the guest device unless explicitly stated; all guest scalar words are big-endian. G/U/O/C source roots, revisions and raw-file hashes are defined in [S2_HOOKS.md](S2_HOOKS.md). Width is a byte count, not a host type size. Verified means the listed storage/operation is established statically; it does not claim live route use. No GPU consumer may read these locations: capture publishes immutable blocks first.

## Draw inputs

| Offset / range | Width | Meaning and capture rule | Evidence / verdict |
|---|---:|---|---|
| +12872 / +12868 | 4 each | Original VS / PS object pointers; resolve registered ShaderProgramId, never call M7 get at draw | G ppc_recomp.51.cpp:3965, :3655; U guest_graphics_hooks.cpp:1199; verified |
| +11992 | 4 | Declaration pointer; bounded metadata on version change or bounded content comparison when writers are incomplete | G ppc_recomp.51.cpp:4246; U guest_graphics_hooks.cpp:1014; verified |
| declaration +24, +52 | 4; 12*count | Element count <=16; element records begin +52, twelve bytes each; same pointer may be rewritten/reused | U guest_graphics_hooks.cpp:1016, :1041; verified |
| +0x480 + 8*fetch_slot | 8 | Raw vertex fetch pair; slots selected by M7 reflection, not just stream zero/palette | G ppc_recomp.50.cpp:8596..8627; U guest_graphics_hooks.cpp:1268; M src/shaders/shader_library.h:28; verified |
| +0x778 / +0x77C | 4 each | Stream-zero fetch slot 95: base/type and size/endian; preserve both raw words | U guest_graphics_hooks.cpp:1903, :1917; O docs/codex-resource-lifecycle.md:1456; verified |
| +0x770 / +0x774 | 4 each | Palette fetch slot 94; register-indexed fetch may need the entire valid stream | U guest_graphics_hooks.cpp:1232..1242; verified |
| +12636 + 4*stream | 4 | Bound VB header, plus allocation generation; binding metadata only, no per-draw resource-table scan | G ppc_recomp.50.cpp:8636, :8703; O docs/codex-resource-lifecycle.md:1456; verified |
| +12704 + stream | **1** | Stride in DWORDs; multiply the loaded byte by four to get bytes; not a DWORD load | G ppc_recomp.50.cpp:8705..8710; U guest_graphics_hooks.cpp:1918; verified |
| +12612 | 4 | IB header pointer; header +0 bit 31 selects 32-bit indices, +24 backing, +28 byte length | G ppc_recomp.50.cpp:8891; G ppc_recomp.51.cpp:16428..16438; U guest_graphics_hooks.cpp:2059..2067; verified |
| +1920..6015 | 4096 | 256 VS float4 slots; publish changed chunks, retain original slot numbers | G ppc_recomp.51.cpp:3089..3097; U guest_graphics_hooks.cpp:1280..1286; verified |
| +6016..10111 | 4096 | 256 PS float4 slots; same ownership/slot rule | G ppc_recomp.51.cpp:3216..3224; U guest_graphics_hooks.cpp:1287; verified |
| +10112 / +10128 | 4 per used bool word | VS / PS bool word zero. Setters address `(2528 or 2532 + bit_index/32)*4`; observed reference consumes low 16 bits of each word into shared booleans. Do not infer a larger supported shader bool range from space between fields | G ppc_recomp.51.cpp:3346..3378, :3403..3435; U guest_graphics_hooks.cpp:1362; verified |
| +10144..10207 | 16*4 | VS packed loop slots i0..i15; derivation below | G ppc_recomp.51.cpp:3454..3503; O guest_constant_state.h:133; verified |
| +10208..10271 | 16*4 | PS packed loop slots i0..i15; preserve even though M7 external-loop upload adapter is currently VS-only | G ppc_recomp.51.cpp:3507..3557; M src/shaders/legacy/loop_constants.h:14; verified storage, PS translation support open |
| +0x480 + 24*texture_slot | 24 | Effective texture/sampler fetch words, six u32s. Texture slot and vfetch slot are different interpretations of the same array. SetTexture supports 26 slots; capture only reflected used slots, validating the stage/slot domain | G ppc_recomp.51.cpp:23776..23816; U guest_graphics.cpp:531; U guest_graphics_hooks.cpp:1321; verified |
| +12720 + 4*texture_slot | 4 | Requested texture pointer for binding identity/retirement; never substitute it for effective fetch words | G ppc_recomp.51.cpp:23776..23788; U guest_graphics.cpp:489; verified |
| +0x2F44, +0x2F5E, +0x2F78, +0x2F92, each +slot | 1 each | Anisotropy and volume/filter policy bytes used when constructing effective sampler words; preserve alongside effective words when binding changes | U guest_graphics.cpp:340, :341, :514; C src/guest_device.cpp:84; partly verified canonical policy |
| +0x3148 + 4*color_slot (0..3) / +0x3158 | 4 each | Color targets / depth-stencil header; record logical storage generation, formats, extent, samples and before/after versions, including depth-only targets | U guest_graphics.cpp:657, :666; G ppc_recomp.50.cpp:3978..3988; verified |
| surface header +36 | 4 | Encoded extent; width=((word>>18)&0x3FFF)+1, height=((word>>3)&0x7FFF)+1; native color/depth handles supply these dimensions for original viewport clamping while retaining explicit host storage | U guest_graphics_state.cpp:95..97; C src/guest_device.cpp create/reset; verified for this recipe |
| +0x3218..0x322F | 6*4 | Logical viewport x/y/width/height/minZ/maxZ; retain binary32 bits, transform only in M6 against captured target extent | U guest_graphics_state.cpp:31; C src/guest_device.cpp:100; verified |
| +0x3234..0x3243 / +0x2F00 | 4*4 / 4 | Signed logical scissor rectangle and enable | G ppc_recomp.50.cpp:8439..8449; U guest_graphics_state.cpp:133..137; verified |
| +0x28C4 / +0x28C8 | 4 each | Packed screen-scissor top-left/bottom-right; retain raw state if selected by original packet/state recipe | U guest_graphics_state.cpp:58..76; verified |
| +0x2938, +0x2958, +0x295C, +0x2960 | 4 each | Effective per-target blend controls in RT0..RT3 order; decode these, including alpha, rather than assuming requested factor state is effective | G ppc_recomp.50.cpp:3015..3021; U guest_graphics.cpp:299..319; verified |
| +0x2EF8 / +0x2EFC | 4 each | Requested blend factors / enable, separate-alpha and policy flags; preserve raw requests for comparison, but canonical state derives from effective target controls | G ppc_recomp.50.cpp:2979, :3068; U guest_graphics.cpp:283..305; verified |
| +12036, +12040, +12044, +12048 | 4 each | Requested RT0..RT3 write masks; +10460 is packed RB_COLOR_MASK. Native default RT0 may not have run the original binding setter, so retain the requested masks too | G ppc_recomp.50.cpp:4927..5077; U guest_graphics_hooks.cpp:1477..1481; verified |
| +10548 (0x2934) | 4 | RB_DEPTHCONTROL: depth enable/write/compare; front/back stencil operations/compare and two-sided enable. Effective depth enable also depends on a bound depth target | G ppc_recomp.50.cpp:3988..4390; U guest_graphics_hooks.cpp:1492..1517; verified |
| +10496 / +10492 | 4 each | Front/back stencil words: reference=bits 0..7, read mask=8..15, write mask=16..23; retain the top byte raw. Back fields use appended StateField 46..48, two-sided enable (bit 7 of +10548) uses 45 | G ppc_recomp.50.cpp:4416/4440/4464 front byte stores; :4488/4512/4536 back byte stores; :4124 two-sided bit; verified setter-byte layout (B1 Resume 2); S2_CONTRACT gives the mapping |
| +10556 (0x293C) / +10500 (0x2904) | 4 each | Alpha compare/test-enable control and alpha-reference binary32 (reference setter scales original byte to float) | G ppc_recomp.50.cpp:2945, :3601, :3651; U guest_graphics.cpp:406..422; verified |
| +10568 (0x2948) | 4 | Raster control, cull/front-face/fill/bias enables and primitive restart bit 21; preserve complete packed word | G ppc_recomp.50.cpp:2885..2915, :6393; U guest_graphics.cpp:441..469; verified word, full canonical fields partly verified |
| +10572 (0x294C) | 4 | Viewport-transform control, low six bits used for transformed/screen-space behavior | G ppc_recomp.50.cpp:5841; U guest_graphics_hooks.cpp:1380; verified |
| +10464..10479 | 4*4 | Blend constant color binary32 words; retain the original four words | G ppc_recomp.50.cpp:3730..3745; verified word layout |
| +10832,+10836,+10840,+10844 | 4 each | Front/back depth-bias and slope values written by raster bias setters; preserve raw binary32 words and flags; exact front/back canonical association must be verified before use | G ppc_recomp.50.cpp:4685..4815; partly verified |
| clip-plane coefficient base | OPEN | No verified coefficient base in this inspection. Do not assign +10272 from adjacency. Preserve actual writer range when found; enabled clip-plane use requires classification | Draft M5 requires semantics; original setter/writer and route use open |

## Loop slot derivation

**Derived:** G `ppc_recomp.51.cpp:3457` computes VS destination `device + 4*(2535 + first_slot)`. G `:3486` then executes `stwu r9,4(r10)`: the first store is **four bytes after** that base. Thus VS i0 = `2535*4+4 = 10144`, i15=10204. PS `:3510` uses 2551 and `:3539` uses the same pre-increment, so PS i0=`2551*4+4=10208`, i15=10268. Ranges are contiguous, but the stages are distinct.

The source pointer starts at r5+4. Loads at +7/+3/-1 select bytes r5+11/+7/+3, the low byte of the first three big-endian input i32 lanes. Packing forms `z<<16 | y<<8 | x`; W is zero. M6 sign-extends each of the four packed bytes to the legacy int4 upload: count/start/step/W. U `guest_graphics_hooks.cpp:1296..1301` starts at +10140 and therefore reads the preceding word; U `diagnostic_main.cpp:3923` has the same stale base comment. Neither overrides the original `stwu`. O `guest_constant_state.h:133..174` documents and implements the corrected VS span. No PS slot is supplied by that old VS-only span.

**Measured (compile-only fixture):** `tests/gfx_contract_test.cpp` asserts both endpoints/stage separation and signed lane extremes, including zero W for the original three-lane pack. It does not execute the generated guest setter. M7 `legacy/loop_constants.cpp:31..44` currently materializes external loop constants for VS only; a reachable PS external loop is a C/M7 gap, not permission to bind VS data as PS data.

## Boundary/control reads

| Offset | Width | Purpose / evidence |
|---|---:|---|
| +0,+8,+16,+24,+32 | 8 each | VS float, PS float, render, fetch and short-constant dirty groups; G ppc_recomp.51.cpp:3202, :3329, :3494; G ppc_recomp.52.cpp:26452..26462. Host pending survives guest mask clearing; masks alone do not prove capture freshness |
| +48,+52,+56 | 4 each | Scratch last-written cursor, immediate-space bound and limit; G ppc_recomp.52.cpp:35782, :35791; U guest_graphics.cpp:225..234. Empty cursor is scratch_start-4, not scratch_start |
| +13652 | 4 | UP draw's saved/end scratch cursor restored to +48; G ppc_recomp.51.cpp:26309..26311 |
| +10908,+10912 | 4 each | Original retirement fence/pending state; setters may update prior resource headers or retirement lists. G ppc_recomp.50.cpp:8646..8666; do not erase those guest effects merely to capture a binding |
| +0x2ABC | 1 | Clear/special raster-rectangle mode flags; U guest_graphics.cpp:652; C src/guest_device.cpp:139 |
| +0x35BC + 4*i, i=0..30 | 4 each | Presentation profile, guest dimensions in words 0/1; Reset validation precedes writes. C src/guest_device.cpp:115; U guest_graphics_hooks.cpp:309 |
| +0x3ABC,+0x3AC0,+0x3AC4 | 4 each | Native depth, presentation/front-buffer, native color handles; present validates +0x3AC0/+0x3AC4 and RT0. C src/guest_device.cpp:107, :165; U guest_graphics.cpp:166 |

## Additional scalar state storage

The following original setter destinations are **derived storage evidence, partly verified semantics**, not newly invented registers. Preserve a selected recipe's raw values; canonicalize or reject an enabled field once its meaning is proved. They are not authorization to memcpy the whole device or to interpret PM4. The exact setter/site index follows; packet-only/hardware bookkeeping is not automatically a graphics input. This keeps ambiguous bias/sample/clip state visible for B/A2 instead of silently defaulting it.

| Offset(s) | Width | Meaning currently established | Original evidence |
|---|---:|---|---|
| +10372,+10380,+10384,+10388 | 4 each | Packed target/sample-related words selected by original setters; full field decoding open | G ppc_recomp.50.cpp:5945, :6033, :6121, :6209 |
| +10420,+10564 | 4 each | Coupled control changes in 824E7450; viewport setter also changes +10564 | G ppc_recomp.50.cpp:4580..4582, :5851 |
| +10456 | 4 | Word set by 824E7F98 | G ppc_recomp.50.cpp:6421 |
| +10540,+10544 | 4 each | Packed state words with multiple setters (824E7878..824E7AB8); effective canonical semantics open | G ppc_recomp.50.cpp:5306..5641 |
| +10560, including byte +10562 | 4 / 1 | Packed state and a byte member, setters 824E8168..824E81F8 | G ppc_recomp.50.cpp:6740..6826 |
| +10616,+10620,+10624 | 4 each | Scalar controls; latter two store binary32 bits from original r4 | G ppc_recomp.50.cpp:6240, :6284, :6329 |
| +10680,+10688 | 4 each | Scalar/packed controls in 824E6FF8 / 824E7F30 | G ppc_recomp.50.cpp:3838, :6363 |
| +10692,+10696,+10700,+10704 | 4 each | Binary32 state controls, original r4 bit patterns | G ppc_recomp.50.cpp:6512..6616 |
| +10752 | 4 | Scalar control in 824E7650 | G ppc_recomp.50.cpp:4893 |
| +12052,+12056 | 4 each | Requested depth/stencil enables, distinct from effective +10548 | G ppc_recomp.50.cpp:3978, :4088 |
| +12060,+12068,+12072,+12076 | 4 each | Requested scalar / binary32 state, setters 824E7770..824E7828 | G ppc_recomp.50.cpp:5101, :5130, :5193, :5252 |
| +12204,+12208,+12212,+12216 | 4 each | Requested state that updates the +10372/+10380/+10384/+10388 words above | G ppc_recomp.50.cpp:5883..6209 |
| +13808,+24200 | 4 each | Separate original setter words; whether required by a reachable graphics recipe is open | G ppc_recomp.50.cpp:6850, :3950 |

Stable draws compare fixed scalar state and use host pending for changed owned blocks. Shader embedded records, defaults, state-block restore and inline `sub_8243D728` can bypass public setters. Pending must be retained before dirty retirement; no guest dirty bit, pointer equality, once-per-frame upload marker or page watch is an ownership proof. Unverified canonical state remains an explicit integration gap; see [S2_CONTRACT.md](S2_CONTRACT.md).
