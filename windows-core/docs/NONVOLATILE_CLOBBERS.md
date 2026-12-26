# Nonvolatile register localization (batch 2)

Batch 1's 1,239-candidate conservative context backing has been removed.
The GPL-3.0 upstream register_locals.py from fcf9b77 computes reachable
writes and frame saves, propagates clobbers through callees, and returns
changed registers through the context only where callers need them.

The upstream verified nine-function set is:

- 82A7FFE8, 82A80330: decoder register-file swaps.
- 82A7F688, 82A7FA50, 82A7FBF8: decoder entries calling the swaps.
- 82984D5C: r29.
- 82A5D9EC: r27.
- 82A6DDA0: r29.
- 82A6E044: r24-r30.

Core adapts frame-vector-save recognition to its tracked store helpers.
The measured nonvolatile_ret set and register lists are in the generated
private/register-locals.json; historical batch results remain in git history.
No context-backed register references or decoder-range execution ban remain.
Movie correctness still needs rendered validation.
