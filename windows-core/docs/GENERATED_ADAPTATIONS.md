# Generated-code adaptations

The vendored compiler is unchanged. finish_generation.py adapts its output
into private/adapted, then the build-time register_locals.py post-pass writes
private/generated. Generated game data and source are excluded from Git.

- All XenonRecomp skip/local flags are false. The post-pass enables ctr, xer,
  cr, nonargument and nonvolatile; LR/MSR stay in context.
- Alias definitions become ordinary C++ functions. Recognized switches use
  computed CTR targets; known external tails are direct calls so their register
  inputs enter the whole-program analysis. Unknown constant tails stop generation.
- Scalar/vector/cache-zero stores use the tracked memory API. Reservations
  use per-granule synchronization, with no global execution permit.
- Boot instruction rewrites include vector bounds compare, half-float unpack,
  partial vector stores, counted/summary-overflow branches, eqv, addme, subfze and
  single-float store-with-update and halfword load/store-with-update. The
  halfword updates retain the full 64-bit effective address in RA and use its
  low 32 bits for memory; loads zero-extend and reject RT=RA. Operands are rewritten before localization,
  so the analysis resolves them to locals and explicit context mailboxes.
- `addme` uses the verified upstream 32-bit carry model and full 64-bit GPR
  result, rejecting an invalid carry input. The post-pass recognizes both
  `core::addme` and `core::subfze` assignment helpers as defining their
  destination and XER.CA while reading the source and old carry. This exposes
  their reference-argument write to the existing whole-program analysis.
- Reached `addc` uses the same 32-bit carry and full 64-bit result. Its old
  carry is not an input. The existing typed destination/carry-write analysis
  accepts the `core::addc` namespace as well as upstream's spelling.
- Reached `lfsu` widens the loaded single by integer bit extraction before
  updating the full 64-bit RA. It preserves signed zero, subnormals and NaN
  payloads independently of host FP mode, matching upstream memory_update_forms.
- Reached `lfdu` copies all 64 loaded bits before updating the full 64-bit
  RA, using its low 32 bits for memory. It rejects RA=0 and invalid signed
  displacements, matching upstream `memory_update_forms::load_double_update`.
- Reached `stfdu` writes all 64 source bits through the tracked store before
  updating the full 64-bit RA, with the same address/displacement checks.
  This matches upstream's `store_update<uint64_t>` double-store rewrite.
- Reached `lwzux` captures the full 64-bit indexed effective address before
  loading, so RT may alias RB without changing the address used to update RA.
  The word is zero-extended; RA=0 and RA=RT are rejected as in upstream's
  `load_update<uint32_t>`. Only affected functions gain one local scratch.
- The upstream whole-program analysis transports CRT funclet inputs, volatile
  returns and nonvolatile clobbers; the nine verified clobber outputs are
  seeded even where untranslated decoder paths still stop early. Frame-save
  recognition uses core's tracked vector-store spelling.
- Save/restore helpers retain their LR stack side effects and observed restore
  entries. Batch 1's conservative shared FP/vector fields and typed funclet
  bridges are gone.
- Host time-base reads use the monotonic 49,875,000 Hz compatibility profile.
  FP control state is initialized before guest execution.

Unknown instructions and unsupported targets stop explicitly. There are no
instruction/loop checkpoints, step budgets, decoder-range bans, page-protection
write watches, yield-spin waits, or global permits. Import calls record their
call-site PC from LR. A host fault logs its executable RVA; the generated-code
PDB can resolve that address to the source's preceding guest instruction comment.
Guest exceptions/unwinding and full-game correctness remain unverified.

- Reached movie-decoder halfword operations match upstream `vector_integer.h`:
  `vspltish` fills all eight lanes with the signed five-bit constant, and
  `vsubshs` uses the existing SIMDe signed saturating halfword subtraction.
  Full-vector writes and aliased inputs remain visible to register analysis.
- Reached `cror` / `crorc` use upstream `generate_diagnostic.py` condition-bit
  expressions, including bare `cr0` operands and individual bit dependencies.
- The reached movie routine `sub_828DD738` also needs `vpkswss`, `vcmpequh`,
  `vsrah` and `vslh`. Signed word packing saturates into halfwords with host
  source order B then A; comparisons write full halfword masks; variable
  shifts mask each lane's count to four bits. These match upstream
  `vector_integer.h`, including its existing lack of VSCR[SAT] updates.
- The next reached routine `sub_828A83D8` uses extended-register signed packs,
  signed halfword min/max/greater-than, and wrapping byte subtraction. Their
  direct SIMDe expressions follow the same reference, preserve B/A pack order,
  and expose full destination writes and all aliased sources to localization.
- Reached `vcmpequh.` first writes its full vector, then CR6 LT for all true,
  EQ for none true, and zero GT/SO, matching upstream `set_compare_cr6`.
  Each bit definition precedes the original `mfocrf`; no stale CR6 is read.
- Reached `lbzux` shares the alias-safe full-width address snapshot used by
  `lwzux`, loads one unsigned byte, then updates RA. The snapshot remains
  after the original leading prologue; RA=0 and RA=RT are rejected, as in
  upstream `generate_diagnostic.py` / `memory_update_forms.h`.
- Reached `vrlh` rotates each unsigned halfword by the low four bits of
  its paired count, using C++20 `std::rotl<uint16_t>`. A complete temporary
  preserves aliased sources, matching upstream `vector_integer.h`.
- Reached `vsrh` uses unsigned halfwords and masks each lane count to four
  bits, retaining a complete temporary for aliasing, as in that same reference.
- Reached `ldux` / `stdux` use the same full-width address snapshot. The
  checked 64-bit access precedes the RA update; stores can use the old RA
  as their source. This follows upstream `memory_update_forms.h` and keeps
  all load/store operands visible to the existing register analysis.
- Reached `vavguh` uses unsigned halfword averaging rounded up, without
  intermediate 16-bit overflow, matching upstream `vector_integer.h`.
- Reached `lhzux` extends the same indexed-update path to an unsigned
  halfword, including full-width address capture and rejected RA=0/RA=RT.
- The original DDS factory keeps its body and ABI; a hash-checked typed
  return observation counts successful texture outputs, as documented in
  `HOOK_ABI.md`. Its argument snapshot follows the leading prologue so the
  post-pass still emits all register-local declarations.
