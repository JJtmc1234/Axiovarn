/* SPDX-License-Identifier: GPL-3.0-only */
/* Read-only HHDM alias for kernel text/rodata frames. T034 fix F2, L04-W03. See ax/hhdm_ro.h. */
#include <stdint.h>
#include <ax/hhdm_ro.h>
#include <ax/paging.h>
#include <ax/pmm.h>
#include <ax/mm_cpu.h>

#define P_    1ull
#define W_    2ull
#define PS_   (1ull << 7)
#define PAT2M (1ull << 12)           /* PAT bit in a 2 MiB / 1 GiB leaf (bit 7 in a 4 KiB leaf) */
#define ADDR_ 0x000FFFFFFFFFF000ull
#define PGSZ  0x1000ull

extern char __text_start[], __data_start[];

static uint64_t hhdm;
static uint64_t split_n;

static uint64_t *tbl(uint64_t phys) { return (uint64_t *)(uintptr_t)(hhdm + phys); }

/* Replace the large leaf *slot (at `level` 3 = 1 GiB, 2 = 2 MiB) by a table of 512 smaller leaves with the
 * same attributes. Returns 0 or -12. Fill the new table completely before publishing it. */
static int split(uint64_t *slot, int level)
{
	uint64_t e = *slot;
	uint64_t np = ax_page_alloc(0, AX_ALLOC_ZERO);
	uint64_t *nt;
	uint64_t step = level == 3 ? 0x200000ull : PGSZ;
	uint64_t base = e & ADDR_ & ~(level == 3 ? 0x3FFFFFFFull : 0x1FFFFFull);
	uint64_t attr = e & ~(ADDR_ | PS_ | PAT2M);

	if (!np)
		return -12;
	if (level == 2 && (e & PAT2M))
		attr |= PS_;                 /* PAT moves from bit 12 to bit 7 in a 4 KiB leaf */
	else if (level == 3 && (e & PAT2M))
		attr |= PAT2M;               /* a 2 MiB leaf keeps PAT in bit 12 */
	if (level == 3)
		attr |= PS_;                 /* children of a 1 GiB leaf are 2 MiB leaves */
	nt = tbl(np);
	for (unsigned i = 0; i < 512; i++)
		nt[i] = (base + i * step) | attr;
	*slot = np | P_ | W_;               /* table entry: permissive, the leaves decide */
	split_n++;
	return 0;
}

/* Clear W on the HHDM leaf of one physical 4 KiB frame. */
static int ro_frame(uint64_t phys)
{
	uint64_t va = hhdm + phys;
	uint64_t cr3, *t, *e;

	__asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
	t = tbl(cr3 & ADDR_);
	e = &t[(va >> 39) & 0x1FF];
	if (!(*e & P_))
		return -2;
	t = tbl(*e & ADDR_);
	e = &t[(va >> 30) & 0x1FF];
	if (!(*e & P_))
		return -2;
	if (*e & PS_) {
		int rc = split(e, 3);
		if (rc)
			return rc;
	}
	t = tbl(*e & ADDR_);
	e = &t[(va >> 21) & 0x1FF];
	if (!(*e & P_))
		return -2;
	if (*e & PS_) {
		int rc = split(e, 2);
		if (rc)
			return rc;
	}
	t = tbl(*e & ADDR_);
	e = &t[(va >> 12) & 0x1FF];
	if (!(*e & P_))
		return -2;
	if (*e & W_) {
		*e &= ~W_;
		ax_invlpg(va);
		return 1;
	}
	return 0;
}

int64_t ax_hhdm_protect_image(uint64_t hhdm_offset, uint64_t *split_pages)
{
	uint64_t va = (uint64_t)(uintptr_t)__text_start, end = (uint64_t)(uintptr_t)__data_start;
	int64_t n = 0;

	hhdm = hhdm_offset;
	split_n = 0;
	for (; va < end; va += PGSZ) {
		uint64_t phys;
		int rc;

		if (ax_translate(ax_aspace_kernel(), va, &phys, 0) != 0)
			return -2;
		rc = ro_frame(phys);
		if (rc < 0)
			return rc;
		n += rc;
	}
	ax_tlb_flush_all_local();
	if (split_pages)
		*split_pages = split_n;
	return n;
}
