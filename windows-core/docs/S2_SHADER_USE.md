# S2 shader route-use manifest (A2, OPEN)

**Historical corpus summary; route use was unknown.** M7 recorded 582 distinct
keys, 509 both-format successes and 73 failures (66 VS, 7 PS): 9 relative-constant
rejections, 55 export-register rejections, 7 pixel-output-mask rejections and
2 vertex-texture declaration rejections. These are historical M7 measurements,
not a new scan or evidence of reachability. The original measurements remain
in git history; the binding/key contract is in [SHADER_CACHE.md](SHADER_CACHE.md).

The former 73-row derived seed, including hashes, stage/options and decoded-image
offsets, is omitted from source delivery. Generate a private inventory from your
own game files when investigating corpus coverage; keep its output under an
ignored local directory. This document retains the investigation contract and
aggregate results, not a reusable game-derived shader list.

`ShaderProgramId` is session-local and initially OPEN. A locally generated route
inventory joins the complete hash/stage/options plus translator version and
verifies original container bytes on collision. A raw-only success does not
prove other option combinations. Register containers at create/load, not during
draw. Unknown or failed used variants must be counted/logged and repaired; no
skipped draw is permitted. Corpus success alone does not establish route use.

## Route rows to fill

| Route / capture identity | Stage pair / complete keys + options / translator | Containers / M7 cache/compiler fingerprints | First logical frame / sequence / PC / LR | Used draw count / PSO recipes | Corpus result / failure intersection | Variant test / repair / cold miss evidence | Owner / status |
|---|---|---|---|---|---|---|---|
| Title / menu | OPEN | OPEN | OPEN | unknown | OPEN | OPEN | B/C, OPEN |
| Fixed 5400-tick race route | OPEN | OPEN | OPEN | unknown | OPEN | OPEN | B/C/J, OPEN |
| HUD / alpha / stencil checkpoint | OPEN (record actual alpha/normal/raw bits) | OPEN | OPEN | unknown | OPEN | OPEN | B/C, OPEN |
| Retained-frame replay | Same captured program identities; no guest shader lookup | OPEN | OPEN | unknown | OPEN | OPEN | B/C/I, OPEN |

The route manifest also records M14 identity, assets/input seed, declared constant/fetch ranges, declaration identity, target formats/sample count and complete PSO-relevant effective state. Prebuild route PSOs at load. A first exploratory miss may stall visibly with a diagnostic record; never skip the draw. M7's current external loop adapter is VS-only (`src/shaders/legacy/loop_constants.h:14`); a used PS external-loop case is an additional explicit gap, irrespective of which corpus category it joins. Golden comparisons include OLD skipped/unsupported counts so missing geometry cannot pass by matching a broken baseline.
