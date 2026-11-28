/* SPDX-License-Identifier: GPL-3.0-only */
/* Test-only probe for tests/qemu/kstack-rand.sh (build with -DAX_KSTACK_RAND_PROBE=1). Allocates one kernel stack right after
 * random_boot_init and prints its VA so a script can count distinct values over many boots. Never part of a normal build. */
#ifdef AX_KSTACK_RAND_PROBE
#include <ax/paging.h>
#include <ax/printk.h>
#include <ax/random.h>

void ax_kstack_rand_probe(void)
{
	void *st = ax_kstack_alloc(2);

	printk("AXV-TEST INFO kstack_rand first_va=0x%llx rng=%u\n", (unsigned long long)(uintptr_t)st, rng_seed_state());
	if (st)
		ax_kstack_free(st, 2);
}
#endif
