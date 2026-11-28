/* SPDX-License-Identifier: GPL-3.0-only */
/* PTE encoding (T005, L04-W01). Pure, host testable. */
#include <ax/walk.h>

#define ADDR_4K  0x000FFFFFFFFFF000ull
#define ADDR_2M  0x000FFFFFFFE00000ull
#define ADDR_1G  0x000FFFFFC0000000ull

uint64_t ax_pte_size(int level)
{
	switch (level) {
	case 1: return AX_PAGE_SIZE_4K;
	case 2: return AX_PAGE_SIZE_2M;
	case 3: return AX_PAGE_SIZE_1G;
	default: return 0;
	}
}

uint64_t ax_pte_phys_mask(int level)
{
	switch (level) {
	case 1: return ADDR_4K;
	case 2: return ADDR_2M;
	case 3: return ADDR_1G;
	default: return 0;
	}
}

uint64_t ax_pte_make(uint64_t phys, uint64_t flags, int level)
{
	uint64_t pte = phys & ax_pte_phys_mask(level);
	if (level == 1)
		return pte | (flags & AX_PTE_FLAGS_ALL);
	pte |= (flags & AX_PTE_FLAGS_ALL & ~AX_PTE_PAT) | AX_PTE_PS;
	if (flags & AX_PTE_PAT)
		pte |= AX_PTE_PAT_HUGE;
	return pte;
}

uint64_t ax_pte_make_table(uint64_t table_phys, int user)
{
	return (table_phys & ADDR_4K) | AX_PTE_P | AX_PTE_W | (user ? AX_PTE_U : 0);
}

int ax_pte_is_present(uint64_t pte)
{
	return (pte & AX_PTE_P) != 0;
}

int ax_pte_is_huge(uint64_t pte, int level)
{
	return (level == 2 || level == 3) && (pte & AX_PTE_P) && (pte & AX_PTE_PS);
}

uint64_t ax_pte_get_phys(uint64_t pte, int level)
{
	if (level == 0)
		return pte & ADDR_4K;
	return pte & ax_pte_phys_mask(level);
}

uint64_t ax_pte_get_flags(uint64_t pte, int level)
{
	uint64_t f = pte & AX_PTE_FLAGS_ALL;
	if (level != 1) {
		f &= ~AX_PTE_PAT;          /* bit 7 is PS here */
		if (pte & AX_PTE_PAT_HUGE)
			f |= AX_PTE_PAT;
	}
	return f;
}
