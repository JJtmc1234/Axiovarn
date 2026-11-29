/* SPDX-License-Identifier: MIT */
/* Host test of split() in kernel/mm/hhdm_ro.c (T034 F2): 1 GiB -> 512 x 2 MiB and 2 MiB -> 512 x 4 KiB.
 * The kernel source is #included so the static function is tested as shipped (HHDM_RO_SRC, a path, or a mutated copy for
 * the negative controls). Host-tested, not QEMU-verified; the real CR3 walk (ro_frame) is not run here. */
#include "../axtest.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#ifndef HHDM_RO_SRC
#error "define HHDM_RO_SRC"
#endif
struct axt_state axt;

#include <ax/paging.h>
static int fail_alloc;
static unsigned alloc_calls;
uint64_t ax_page_alloc(unsigned order, uint32_t flags);
uint64_t ax_page_alloc(unsigned order, uint32_t flags)
{
	void *p;
	(void)order;
	alloc_calls++;
	if (fail_alloc)
		return 0;
	p = aligned_alloc(4096, 4096);
	if (!p)
		return 0;
	memset(p, (flags & 1) ? 0 : 0xA5, 4096);   /* AX_ALLOC_ZERO asked: zero. Otherwise poison, so a missed fill shows */
	return (uint64_t)(uintptr_t)p;             /* hhdm == 0 in this test: "physical" is the host pointer */
}
struct ax_aspace *ax_aspace_kernel(void) { return 0; }
int ax_translate(struct ax_aspace *as, uint64_t v, uint64_t *p, uint32_t *f) { (void)as; (void)v; (void)p; (void)f; return -1; }
void ax_tlb_flush_all_local(void) {}
#define __text_start t_text_start   /* glibc already defines __data_start */
#define __data_start t_data_start
#include HHDM_RO_SRC
char t_text_start[1], t_data_start[1];   /* stand-ins for the linker symbols ax_hhdm_protect_image references (not exercised here) */

#define NXB   (1ull << 63)
#define PKEY  (0xFull << 59)
#define LOW   (0x1ull | 0x2ull | 0x4ull | 0x8ull | 0x10ull | 0x20ull | 0x40ull | 0x100ull)  /* P W U PWT PCD A D G */

static int expect_children(const uint64_t *t, uint64_t base, uint64_t step, uint64_t attr)
{
	for (unsigned i = 0; i < 512; i++)
		if (t[i] != ((base + i * step) | attr))
			return 0;
	return 1;
}

int main(void)
{
	uint64_t slot, *nt;
	uint64_t b2m = 0x40200000ull, b1g = 0x80000000ull;
	uint64_t attr;
	int rc;

	hhdm = 0;
	AXT_BEGIN("host_hhdm_split");

	/* 2 MiB -> 4 KiB, no PAT, NX set, all other attribute bits set */
	attr = LOW | NXB | PKEY;
	slot = b2m | attr | PS_;
	rc = split(&slot, 2);
	nt = (uint64_t *)(uintptr_t)(slot & ADDR_);
	AXT_EQ("2m_rc0", rc, 0);
	AXT_EQ("2m_slot_is_table", slot & (PS_ | P_ | W_), P_ | W_);
	AXT_CHECK("2m_children_carry_attrs_and_nx", expect_children(nt, b2m, 0x1000, attr));
	AXT_CHECK("2m_children_not_large", !(nt[0] & PS_) && (nt[0] & NXB));
	free(nt);

	/* 2 MiB with PAT (bit 12) -> 4 KiB with PAT in bit 7 */
	slot = b2m | attr | PS_ | PAT2M;
	rc = split(&slot, 2);
	nt = (uint64_t *)(uintptr_t)(slot & ADDR_);
	AXT_CHECK("2m_pat_moves_12_to_7", rc == 0 && expect_children(nt, b2m, 0x1000, attr | PS_));  /* bit 12 of a 4K child is address: full equality is the check */
	free(nt);

	/* 2 MiB executable (no NX) stays executable: F2 carries X/NX unchanged */
	slot = b2m | LOW | PS_;
	rc = split(&slot, 2);
	nt = (uint64_t *)(uintptr_t)(slot & ADDR_);
	AXT_CHECK("2m_no_nx_stays_no_nx", rc == 0 && expect_children(nt, b2m, 0x1000, LOW) && !(nt[511] & NXB));
	free(nt);

	/* 1 GiB -> 2 MiB, children are large leaves, NX kept */
	slot = b1g | attr | PS_;
	rc = split(&slot, 3);
	nt = (uint64_t *)(uintptr_t)(slot & ADDR_);
	AXT_CHECK("1g_children_2m_large_carry_nx", rc == 0 && expect_children(nt, b1g, 0x200000, attr | PS_));
	AXT_CHECK("1g_last_child_addr", (nt[511] & ADDR_) == b1g + 511ull * 0x200000);
	free(nt);

	/* 1 GiB with PAT (bit 12) -> 2 MiB with PAT staying in bit 12 */
	slot = b1g | attr | PS_ | PAT2M;
	rc = split(&slot, 3);
	nt = (uint64_t *)(uintptr_t)(slot & ADDR_);
	AXT_CHECK("1g_pat_stays_bit12", rc == 0 && expect_children(nt, b1g, 0x200000, attr | PS_ | PAT2M));
	free(nt);

	/* the new table is completely written (allocator hands out poison unless ZERO is requested) */
	slot = b2m | attr | PS_;
	rc = split(&slot, 2);
	nt = (uint64_t *)(uintptr_t)(slot & ADDR_);
	{ int poison = 0; for (unsigned i = 0; i < 512; i++) if (nt[i] == 0xA5A5A5A5A5A5A5A5ull) poison++;
	  AXT_EQ("no_poison_left_in_table", rc == 0 ? poison : 1, 0); }
	free(nt);

	/* ENOMEM leaves the slot untouched */
	fail_alloc = 1;
	slot = b2m | attr | PS_;
	{ uint64_t before = slot; rc = split(&slot, 2);
	  AXT_CHECK("enomem_returns_and_keeps_slot", rc == -12 && slot == before); }
	fail_alloc = 0;

	AXT_EQ("one_alloc_per_split_call", alloc_calls, 7);   /* 6 splits + 1 refused (ENOMEM) */

	AXT_END();
	return axt.fail ? 1 : 0;
}
