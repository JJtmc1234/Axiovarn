<!-- SPDX-License-Identifier: MIT -->
# MMIO window: random start offset (T042 follow-up, L04-W03)

DEPENDS on agent/L06-rng-first 15522e3e (kmain: random_boot_init before arch_init) and merges AFTER it. Without it the RNG is unseeded when
`ax_mmio_init` runs, so the code falls back to offset 0 with one WARN line (harmless, but no randomisation).

`ax_mmio_init` moves the bump pointer to a random page-aligned offset in the lower half of the 64 GiB window (23 bits) if `rng_get_bytes` succeeds
(state 2 only). Unseeded or weak RNG: offset 0 and one log line without any offset or address. Pinned to 0 for host builds and `-DAX_MMIO_NO_RAND=1`.
The window top stays free (mm_nx_test uses its last two pages). Test: `tests/qemu/mmio-rand.sh [N]` (test-only probe `AX_MMIO_RAND_PROBE` prints the LAPIC VA;
RANDOM build must show more than one distinct value, CONTROL build exactly one).
Limits: first-map position only; no lock (v1); real hardware UNVERIFIED.
