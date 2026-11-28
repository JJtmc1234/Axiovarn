<!-- SPDX-License-Identifier: MIT -->
# Kernel stack arena: random start offset (T042 follow-up, L04-W03)

On the first `ax_kstack_alloc` the bump pointer moves to a random page-aligned offset in the lower half of the 64 GiB arena (23 bits).
Unseeded or weak RNG (`rng_get_bytes` fails unless the state is 2): offset stays 0, one log line without the offset.
Pinned to 0 for host tests, `AX_KSTACK_TEST_SIZE` builds and `-DAX_KSTACK_NO_RAND=1`. Test: `tests/qemu/kstack-rand.sh [N]` (random build
must show more than one distinct first VA, the control build exactly one; the VA is printed only by the test-only `AX_KSTACK_RAND_PROBE` probe).

Limits: first stack only; no per-stack gaps; no lock (v1, no SMP). Real hardware UNVERIFIED.

OPEN ITEM for L06/L16: the `mm_kstack_guard` selftest runs inside `arch_init`, before `random_boot_init`, so it always runs at offset 0 and the
extra WARN line shows up in selftest builds. A randomised-base run of that suite needs it moved after `random_boot_init`.
