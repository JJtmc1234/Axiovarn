/* SPDX-License-Identifier: GPL-3.0-only */
/* Early boot page source. See ax/early_alloc.h. Owner: L04-W06. */
#include <ax/early_alloc.h>

#define PAGE        4096ull
#define MIN_BASE    0x100000ull   /* stay above 1 MiB (legacy/AP trampoline area) */

static uint64_t e_base, e_next, e_end, e_hhdm;
static int e_ready;

int ax_early_alloc_init(const struct ax_region *regions, size_t nregions, uint64_t hhdm_offset)
{
	if (e_ready)
		return -16;  /* -EBUSY */
	if (!regions)
		return -22;  /* -EINVAL */
	for (size_t i = 0; i < nregions; i++) {
		uint64_t b = regions[i].base, e = regions[i].end;
		if (regions[i].zone == AX_ZONE_LOW1M || e <= b)
			continue;
		if (b < MIN_BASE)
			b = MIN_BASE;
		b = (b + PAGE - 1) & ~(PAGE - 1);
		e &= ~(PAGE - 1);
		if (e <= b || (e - b) < AX_EARLY_PAGES * PAGE)
			continue;
		e_base = e_next = b;
		e_end = b + AX_EARLY_PAGES * PAGE;
		e_hhdm = hhdm_offset;
		e_ready = 1;
		return 0;
	}
	return -12;  /* -ENOMEM */
}

uint64_t ax_early_alloc_page(void)
{
	if (!e_ready || e_next >= e_end)
		return 0;
	uint64_t pa = e_next;
	e_next += PAGE;
	volatile uint64_t *p = (volatile uint64_t *)(uintptr_t)(e_hhdm + pa);
	for (unsigned i = 0; i < PAGE / 8; i++)
		p[i] = 0;
	return pa;
}

void ax_early_alloc_used(uint64_t *base, uint64_t *len)
{
	*base = e_base;
	*len = e_ready ? e_next - e_base : 0;
}

void ax_early_alloc_pool(uint64_t *base, uint64_t *len)
{
	*base = e_base;
	*len = e_ready ? e_end - e_base : 0;
}
