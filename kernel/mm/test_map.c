/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite mm_map: ax_map/ax_map_alloc/ax_unmap/ax_protect/ax_translate, W^X, user range checks.
 * Owner: L04-W13. Uses fresh address spaces; never touches the kernel space. */
#ifdef AXV_SELFTEST
#include "test_mm.h"
#include "../arch/x86_64/test_axv.h"
#include <ax/paging.h>
#include <ax/pmm.h>

#define EINVAL_ (-22)
#define ENOENT_ (-2)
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

unsigned axv_test_map(void)
{
	struct axv_suite s;
	axv_begin(&s, "mm_map");

	uint64_t f_start = free_total();
	struct ax_aspace *as = ax_aspace_new();
	axv_check(&s, "aspace_new", as != 0);
	if (!as) {
		axv_end(&s);
		return s.fail;
	}
	uint64_t phys = 0;
	uint32_t fl = 0;

	axv_check(&s, "map_alloc_rw_user", ax_map_alloc(as, UVA, 3 * 4096, AX_MAP_USER | AX_MAP_WRITE) == 0);
	axv_check(&s, "translate_mapped", ax_translate(as, UVA + 4096, &phys, &fl) == 0 && phys && (phys & 0xFFF) == 0);
	axv_check(&s, "flags_user_write_noexec", (fl & AX_MAP_USER) && (fl & AX_MAP_WRITE) && !(fl & AX_MAP_EXEC));
	{
		uint64_t p2 = 0;
		axv_check(&s, "translate_keeps_offset", ax_translate(as, UVA + 4096 + 0x123, &p2, 0) == 0 && p2 == phys + 0x123);
	}
	axv_check(&s, "translate_unmapped_enoent", ax_translate(as, UVA + 8 * 4096, &phys, 0) == ENOENT_);

	/* protect: drop write, then make executable (no write) */
	axv_check(&s, "protect_to_readonly", ax_protect(as, UVA, 3 * 4096, AX_MAP_USER) == 0);
	axv_check(&s, "protect_readonly_flags", ax_translate(as, UVA, &phys, &fl) == 0 && !(fl & AX_MAP_WRITE) && (fl & AX_MAP_USER));
	axv_check(&s, "protect_to_exec", ax_protect(as, UVA, 4096, AX_MAP_USER | AX_MAP_EXEC) == 0);
	axv_check(&s, "protect_exec_flags", ax_translate(as, UVA, &phys, &fl) == 0 && (fl & AX_MAP_EXEC) && !(fl & AX_MAP_WRITE));
	axv_check(&s, "protect_unmapped_enoent", ax_protect(as, UVA + 16 * 4096, 4096, AX_MAP_USER) == ENOENT_);

	/* W^X: rejected everywhere */
	axv_check(&s, "wx_map_alloc_rejected", ax_map_alloc(as, UVA + 0x100000, 4096, AX_MAP_USER | AX_MAP_WRITE | AX_MAP_EXEC) == EINVAL_);
	axv_check(&s, "wx_map_rejected", ax_map(as, UVA + 0x100000, 0x1000, 4096, AX_MAP_USER | AX_MAP_WRITE | AX_MAP_EXEC) == EINVAL_);
	axv_check(&s, "wx_protect_rejected", ax_protect(as, UVA + 4096, 4096, AX_MAP_USER | AX_MAP_WRITE | AX_MAP_EXEC) == EINVAL_);
	axv_check(&s, "wx_nothing_mapped_after_reject", ax_translate(as, UVA + 0x100000, &phys, 0) == ENOENT_);
	axv_check(&s, "wx_protect_left_flags_unchanged", ax_translate(as, UVA + 4096, &phys, &fl) == 0 && !(fl & AX_MAP_WRITE));

	/* user range rules */
	axv_check(&s, "user_below_min_rejected", ax_map_alloc(as, 0x1000, 4096, AX_MAP_USER | AX_MAP_WRITE) == EINVAL_);
	axv_check(&s, "user_at_user_max_rejected", ax_map_alloc(as, AX_USER_MAX - 4096, 2 * 4096, AX_MAP_USER | AX_MAP_WRITE) == EINVAL_);
	axv_check(&s, "user_in_kernel_half_rejected", ax_map_alloc(as, 0xFFFFD00000000000ull, 4096, AX_MAP_USER | AX_MAP_WRITE) == EINVAL_);
	axv_check(&s, "kernel_flags_in_user_half_rejected", ax_map_alloc(as, UVA + 0x200000, 4096, AX_MAP_WRITE) == EINVAL_);
	axv_check(&s, "len_overflow_rejected", ax_map_alloc(as, UVA, (size_t)-4096, AX_MAP_USER | AX_MAP_WRITE) != 0);
	axv_check(&s, "unaligned_rejected", ax_map_alloc(as, UVA + 0x300001, 4096, AX_MAP_USER | AX_MAP_WRITE) != 0);

	/* ax_map of a caller-owned frame is not freed on unmap */
	uint64_t fr = ax_page_alloc(0, AX_ALLOC_ZERO);
	axv_check(&s, "map_explicit_frame", fr && ax_map(as, UVA + 0x500000, fr, 4096, AX_MAP_USER | AX_MAP_WRITE) == 0);
	uint64_t f1 = free_total();	/* after the map: it may have taken page-table pages */
	axv_check(&s, "translate_explicit_frame", ax_translate(as, UVA + 0x500000, &phys, 0) == 0 && phys == fr);
	ax_unmap(as, UVA + 0x500000, 4096);
	axv_check(&s, "unmap_not_owned_frame_kept", free_total() == f1 && ax_translate(as, UVA + 0x500000, &phys, 0) == ENOENT_);
	uint64_t f2 = free_total();
	if (fr)
		ax_page_free(fr, 0);
	axv_check(&s, "caller_frame_freed_once", free_total() == f2 + 1);

	/* unmap of owned range frees frames; unmapped pages ignored */
	uint64_t f3 = free_total();
	axv_check(&s, "unmap_owned_ok", ax_unmap(as, UVA, 8 * 4096) == 0);
	axv_check(&s, "unmap_frees_frames", free_total() == f3 + 3);
	axv_check(&s, "unmap_removes_translation", ax_translate(as, UVA, &phys, 0) == ENOENT_);

	/* destroy returns everything incl. page-table pages: exact baseline */
	struct ax_aspace *as2 = ax_aspace_new();
	ax_map_alloc(as2, UVA, 16 * 4096, AX_MAP_USER | AX_MAP_WRITE);
	ax_map_alloc(as2, 0x7000000000ull, 4096, AX_MAP_USER | AX_MAP_WRITE);
	ax_aspace_destroy(as2);
	ax_aspace_destroy(as);
	axv_check(&s, "destroy_no_leak_exact_baseline", free_total() == f_start);

	axv_end(&s);
	return s.fail;
}
#endif
