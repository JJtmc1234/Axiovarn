/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/pte.h - x86-64 page-table entry bits and encoding (T005, L04-W01). Pure, stdint only.
 * Owned by L04-W01. kernel/mm/pte.c implements the functions. */
#ifndef AX_PTE_H
#define AX_PTE_H

#include <stdint.h>

/* Logical PTE flags. Same bit positions as a 4K PTE. AX_PTE_PAT is the PAT bit
 * of the page; ax_pte_make() moves it to bit 12 for 2M/1G leaves, where bit 7 is PS. */
#define AX_PTE_P     (1ull << 0)
#define AX_PTE_W     (1ull << 1)
#define AX_PTE_U     (1ull << 2)
#define AX_PTE_PWT   (1ull << 3)
#define AX_PTE_PCD   (1ull << 4)
#define AX_PTE_A     (1ull << 5)
#define AX_PTE_D     (1ull << 6)
#define AX_PTE_PAT   (1ull << 7)
#define AX_PTE_G     (1ull << 8)
#define AX_PTE_OWNED (1ull << 9)    /* software (AVL) bit: the mapping owns the frame. Ignored by hardware, kept on split. */
#define AX_PTE_NX    (1ull << 63)
#define AX_PTE_FLAGS_ALL (AX_PTE_P | AX_PTE_W | AX_PTE_U | AX_PTE_PWT | AX_PTE_PCD | \
			  AX_PTE_A | AX_PTE_D | AX_PTE_PAT | AX_PTE_G | AX_PTE_OWNED | AX_PTE_NX)

#define AX_PTE_PS        (1ull << 7)    /* raw: huge leaf at level 2 or 3 */
#define AX_PTE_PAT_HUGE  (1ull << 12)   /* raw: PAT bit of a huge leaf */

#define AX_PAGE_SIZE_4K  0x1000ull
#define AX_PAGE_SIZE_2M  0x200000ull
#define AX_PAGE_SIZE_1G  0x40000000ull
/* Address bits of a 4K leaf or a table pointer ONLY. A 2M leaf has PAT in bit 12 and a 1G leaf
 * uses bits 12..29 for PAT/zeros: use ax_pte_get_phys(pte, level) for leaves of any size. */
#define AX_PTE_ADDR      0x000FFFFFFFFFF000ull

/* ---- PTE encoding (pure) ---- */
uint64_t ax_pte_size(int level);                 /* 4K/2M/1G for leaf level 1..3, 0 otherwise */
uint64_t ax_pte_phys_mask(int level);            /* address bits of a leaf at that level */
/* Build a leaf entry. phys must be aligned to the leaf size and below 2^52
 * (the walker checks; this function just masks). P is NOT added automatically. */
uint64_t ax_pte_make(uint64_t phys, uint64_t flags, int level);
uint64_t ax_pte_make_table(uint64_t table_phys, int user);   /* P|W (+U), no NX */
int      ax_pte_is_present(uint64_t pte);
int      ax_pte_is_huge(uint64_t pte, int level);            /* PS leaf at level 2 or 3 */
uint64_t ax_pte_get_phys(uint64_t pte, int level);           /* leaf (level 1..3) or table (level 0 = table) */
uint64_t ax_pte_get_flags(uint64_t pte, int level);          /* logical flags of a leaf, PAT moved back to bit 7 */

#endif /* AX_PTE_H */
