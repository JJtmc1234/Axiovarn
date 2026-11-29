/* SPDX-License-Identifier: GPL-3.0-only */
/* Test-only probe for tests/qemu/mmio-rand.sh (build with -DAX_MMIO_RAND_PROBE=1): prints the VA of the LAPIC MMIO page so a script can
 * count distinct values over many boots. Never part of a normal build. */
#ifdef AX_MMIO_RAND_PROBE
#include <stdint.h>
#include <ax/mmio.h>
#include <ax/printk.h>
#include <ax/random.h>

void ax_mmio_rand_probe(void)
{
	void *v = ax_mmio_map(0xFEE00000ull, 0x1000);

	printk("AXV-TEST INFO mmio_rand first_va=0x%llx rng=%u\n", (unsigned long long)(uintptr_t)v, rng_seed_state());
}
#endif
