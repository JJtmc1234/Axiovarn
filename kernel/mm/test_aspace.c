/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite mm_aspace: new/clone/switch/destroy. Owner: L04-W13. */
#ifdef AXV_SELFTEST
#include "test_mm.h"
#include "../arch/x86_64/test_axv.h"
#include <ax/paging.h>
#include <ax/pmm.h>
#include <ax/mm_cpu.h>
#include <ax/string.h>

#define UVA 0x400000ull

static uint64_t free_total(void)
{
	struct ax_pmm_stats st;
	uint64_t t = 0;
	ax_pmm_get_stats(&st);
	for (int i = 0; i < AX_ZONE_COUNT; i++)
		t += st.free_pages[i];
	return t;
}

unsigned axv_test_aspace(void)
{
	struct axv_suite s;
	axv_begin(&s, "mm_aspace");

	uint64_t f_start = free_total();
	struct ax_aspace *k = ax_aspace_kernel();
	axv_check(&s, "kernel_aspace_exists", k != 0);
	axv_check(&s, "current_is_kernel_at_start", ax_aspace_current() == k);
	axv_check(&s, "kernel_root_matches_cr3", ax_aspace_root_phys(k) == (ax_cr3_read() & AX_PTE_ADDR_MASK));

	struct ax_aspace *a = ax_aspace_new();
	axv_check(&s, "new_distinct_root", a != 0 && ax_aspace_root_phys(a) != ax_aspace_root_phys(k));
	if (!a) {
		axv_end(&s);
		return s.fail;
	}

	/* kernel half is shared: PML4 slots 256..511 of the new root equal the kernel's */
	{
		uint64_t *ra = ax_phys_to_virt(ax_aspace_root_phys(a));
		uint64_t *rk = ax_phys_to_virt(ax_aspace_root_phys(k));
		int same = 1, ulow_empty = 1;
		for (int i = 256; i < 512; i++)
			same &= ra[i] == rk[i];
		for (int i = 0; i < 256; i++)
			ulow_empty &= ra[i] == 0;
		axv_check(&s, "kernel_half_shared", same);
		axv_check(&s, "user_half_empty_in_new", ulow_empty);
	}

	/* fill A with a pattern through copy_to, clone, then diverge */
	uint8_t pat[4096], got[4096];
	for (int i = 0; i < 4096; i++)
		pat[i] = (uint8_t)(i * 7 + 1);
	ax_map_alloc(a, UVA, 2 * 4096, AX_MAP_USER | AX_MAP_WRITE);
	axv_check(&s, "write_pattern_into_a", ax_aspace_copy_to(a, UVA, pat, 4096) == 0);

	struct ax_aspace *b = ax_aspace_clone(a);
	axv_check(&s, "clone_nonnull", b != 0 && b != a);
	if (b) {
		uint64_t pa = 0, pb = 0;
		ax_translate(a, UVA, &pa, 0);
		int tb = ax_translate(b, UVA, &pb, 0);
		axv_check(&s, "clone_maps_same_va", tb == 0);
		axv_check(&s, "clone_deep_copies_frames", tb == 0 && pa != pb);
		memset(got, 0, 4096);
		ax_aspace_copy_from(b, got, UVA, 4096);
		axv_check(&s, "clone_content_equal", memcmp(got, pat, 4096) == 0);

		/* diverge: modify A, B must not change */
		uint8_t x = 0xEE;
		ax_aspace_copy_to(a, UVA, &x, 1);
		uint8_t gb = 0;
		ax_aspace_copy_from(b, &gb, UVA, 1);
		axv_check(&s, "clone_isolated_from_parent", gb == pat[0]);

		/* switch: the same user VA reads different bytes under A and B */
		ax_aspace_switch(a);
		axv_check(&s, "current_after_switch_a", ax_aspace_current() == a);
		uint8_t ra = *(volatile uint8_t *)UVA;
		ax_aspace_switch(b);
		uint8_t rb = *(volatile uint8_t *)UVA;
		ax_aspace_switch(k);
		axv_check(&s, "switch_changes_visible_memory", ra == 0xEE && rb == pat[0]);
		axv_check(&s, "switch_back_to_kernel", ax_aspace_current() == k &&
			  (ax_cr3_read() & AX_PTE_ADDR_MASK) == ax_aspace_root_phys(k));
		axv_check(&s, "kernel_still_runs_after_switches", ({ volatile int v = 41; v + 1 == 42; }));
		ax_aspace_destroy(b);
	}
	ax_aspace_destroy(a);
	axv_check(&s, "destroy_no_leak_exact_baseline", free_total() == f_start);

	axv_end(&s);
	return s.fail;
}
#endif
