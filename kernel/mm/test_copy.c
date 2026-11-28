/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite mm_copy: ax_aspace_copy_to/from/zero. Owner: L04-W13. */
#ifdef AXV_SELFTEST
#include "test_mm.h"
#include "../arch/x86_64/test_axv.h"
#include <ax/paging.h>
#include <ax/string.h>

#define EFAULT_ (-14)
#define UVA 0x400000ull

unsigned axv_test_copy(void)
{
	struct axv_suite s;
	axv_begin(&s, "mm_copy_aspace");

	struct ax_aspace *as = ax_aspace_new();
	if (!as) {
		axv_fail(&s, "aspace_new");
		axv_end(&s);
		return s.fail;
	}
	ax_map_alloc(as, UVA, 3 * 4096, AX_MAP_USER | AX_MAP_WRITE);

	static uint8_t src[6000], dst[6000];
	for (int i = 0; i < 6000; i++)
		src[i] = (uint8_t)(i * 13 + 5);

	/* spans a page boundary: starts 1000 bytes before the end of page 0 */
	axv_check(&s, "copy_to_across_page_boundary", ax_aspace_copy_to(as, UVA + 4096 - 1000, src, 5000) == 0);
	memset(dst, 0, sizeof dst);
	axv_check(&s, "copy_from_roundtrip", ax_aspace_copy_from(as, dst, UVA + 4096 - 1000, 5000) == 0 &&
		  memcmp(src, dst, 5000) == 0);

	axv_check(&s, "copy_len_zero_ok", ax_aspace_copy_to(as, UVA, src, 0) == 0);

	/* works on a read-only page (ELF loading writes through the HHDM) */
	ax_protect(as, UVA, 3 * 4096, AX_MAP_USER);
	axv_check(&s, "copy_to_readonly_page_ok", ax_aspace_copy_to(as, UVA, src, 100) == 0);
	memset(dst, 0, 100);
	ax_aspace_copy_from(as, dst, UVA, 100);
	axv_check(&s, "readonly_copy_content", memcmp(src, dst, 100) == 0);

	/* unmapped -> -EFAULT */
	axv_check(&s, "copy_to_unmapped_efault", ax_aspace_copy_to(as, UVA + 0x10000000, src, 8) == EFAULT_);
	axv_check(&s, "copy_from_unmapped_efault", ax_aspace_copy_from(as, dst, UVA + 0x10000000, 8) == EFAULT_);
	axv_check(&s, "copy_runs_off_end_efault", ax_aspace_copy_to(as, UVA + 2 * 4096, src, 2 * 4096) == EFAULT_);

	/* zero (ELF .bss) */
	ax_protect(as, UVA, 3 * 4096, AX_MAP_USER | AX_MAP_WRITE);
	ax_aspace_copy_to(as, UVA, src, 4096);
	axv_check(&s, "zero_ok", ax_aspace_zero(as, UVA + 100, 3000) == 0);
	memset(dst, 0xFF, 4096);
	ax_aspace_copy_from(as, dst, UVA, 4096);
	int ok = memcmp(dst, src, 100) == 0 && memcmp(dst + 3100, src + 3100, 996) == 0;
	for (int i = 100; i < 3100; i++)
		ok &= dst[i] == 0;
	axv_check(&s, "zero_exact_range_only", ok);
	axv_check(&s, "zero_unmapped_efault", ax_aspace_zero(as, UVA + 0x10000000, 8) == EFAULT_);

	ax_aspace_destroy(as);
	axv_end(&s);
	return s.fail;
}
#endif
