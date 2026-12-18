# Cleanup-funclet inputs (batch 2)

The upstream register-local post-pass replaces batch 1's explicit bridges.
Its live-in analysis flushes r12 and any inherited GPRs before direct calls;
INDIRECT_READS includes r12 for indirect CRT funclet calls. Generated functions
keep their ordinary PPC_FUNC ABI and remain callable through the function table.
The runtime integration test invokes the real sub_824E2A40 through this ABI
and checks both caller-frame inputs by taking its critical-section release path,
plus stack and LR restoration.

This does not implement guest exception propagation or setjmp/longjmp.
