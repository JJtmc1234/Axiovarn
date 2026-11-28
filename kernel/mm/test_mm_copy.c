/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite mm_copy: ax_aspace_copy_to/from/zero on the real mapping layer, in an address
 * space that is NOT current, on read-only and NX pages. Compiled only with
 * -DAXV_SELFTEST=1. Owner: L04-W08. UNVERIFIED until run in QEMU.
 * W13: call axv_test_mm_copy() from ax_mm_selftest() after paging init. */
#ifdef AXV_SELFTEST
#include <stddef.h>
#include <stdint.h>
#include <ax/pmm.h>
#include <ax/paging.h>
#include "../arch/x86_64/test_axv.h"

unsigned axv_test_mm_copy(void);

#define UBASE 0x400000ull   /* inside the user range */

static uint8_t *frame(struct ax_aspace *as, uint64_t va)
{
	uint64_t p;
	if (ax_translate(as, va, &p, NULL) != 0) return NULL;
	return ax_phys_to_virt(p);
}

unsigned axv_test_mm_copy(void)
{
	struct axv_suite s;
	axv_begin(&s, "mm_copy");

	struct ax_aspace *as = ax_aspace_new();
	axv_check(&s, "aspace_new", as != NULL);
	if (!as) { axv_end(&s); return s.fail; }

	/* page 0,1,2 mapped, page 3 left unmapped */
	axv_check(&s, "map_alloc", ax_map_alloc(as, UBASE, 3 * AX_PAGE_SIZE, AX_MAP_USER | AX_MAP_WRITE) == 0);

	uint8_t src[6000], out[6000];
	for (size_t i = 0; i < sizeof src; i++) src[i] = (uint8_t)(i * 13 + 5);

	/* spans pages 0..1 with an unaligned start; the space is not loaded in CR3 */
	axv_check(&s, "not_current", ax_aspace_current() != as);
	axv_check(&s, "copy_to_spanning", ax_aspace_copy_to(as, UBASE + 3000, src, sizeof src) == 0);
	for (size_t i = 0; i < sizeof out; i++) out[i] = 0;
	axv_check(&s, "copy_from_matches", ax_aspace_copy_from(as, out, UBASE + 3000, sizeof out) == 0 &&
		  __builtin_memcmp(src, out, sizeof src) == 0);
	uint8_t *f0 = frame(as, UBASE);
	axv_check(&s, "frame_alias_has_data", f0 && f0[3000] == src[0] && f0[4095] == src[1095]);

	/* zero across a boundary */
	axv_check(&s, "zero_spanning", ax_aspace_zero(as, UBASE + 4090, 12) == 0);
	uint8_t *f1 = frame(as, UBASE + AX_PAGE_SIZE);
	int z = f0 && f1;
	for (int i = 4090; z && i < 4096; i++) if (f0[i]) z = 0;
	for (int i = 0; z && i < 6; i++) if (f1[i]) z = 0;
	axv_check(&s, "zeroed_bytes", z && f1[6] == src[(4096 - 3000) + 6]);

	/* read-only page: ax_protect drops WRITE, copy must still work */
	axv_check(&s, "protect_ro", ax_protect(as, UBASE + AX_PAGE_SIZE, AX_PAGE_SIZE, AX_MAP_USER) == 0);
	uint32_t fl = 0; uint64_t ph;
	axv_check(&s, "page_is_ro_nx", ax_translate(as, UBASE + AX_PAGE_SIZE, &ph, &fl) == 0 &&
		  !(fl & AX_MAP_WRITE) && !(fl & AX_MAP_EXEC));
	axv_check(&s, "copy_to_ro_page", ax_aspace_copy_to(as, UBASE + AX_PAGE_SIZE + 10, "AXV", 3) == 0);
	uint8_t *f1b = frame(as, UBASE + AX_PAGE_SIZE);
	axv_check(&s, "ro_page_written", f1b && f1b[10] == 'A' && f1b[12] == 'V');

	/* unmapped page -> -EFAULT (14); earlier pages are written, no rollback */
	axv_check(&s, "unmapped_to_efault", ax_aspace_copy_to(as, UBASE + 2 * AX_PAGE_SIZE + 4000, src, 500) == -14);
	axv_check(&s, "unmapped_from_efault", ax_aspace_copy_from(as, out, UBASE + 3 * AX_PAGE_SIZE, 1) == -14);
	axv_check(&s, "unmapped_zero_efault", ax_aspace_zero(as, UBASE + 3 * AX_PAGE_SIZE - 1, 2) == -14);
	axv_check(&s, "len0_ok_null_rejected", ax_aspace_copy_to(as, UBASE, src, 0) == 0 && ax_aspace_copy_to(NULL, UBASE, src, 1) == -22);

	ax_aspace_destroy(as);
	axv_end(&s);
	return s.fail;
}
#endif
