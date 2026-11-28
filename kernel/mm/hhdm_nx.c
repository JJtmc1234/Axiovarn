/* SPDX-License-Identifier: GPL-3.0-only */
/* HHDM non-executable enforcement. T034 fix F1, L04-W03. See ax/hhdm_nx.h. */
#include <stdint.h>
#include <ax/hhdm_nx.h>
#include <ax/paging.h>
#include <ax/mm_cpu.h>

#define P_    1ull
#define PS_   (1ull << 7)
#define NX_   (1ull << 63)
#define ADDR_ 0x000FFFFFFFFFF000ull
#define EFER_NXE (1ull << 11)

static uint64_t hhdm;
static uint64_t lo_va, hi_va;
static int64_t changed;
static uint64_t was_nx;

static void walk(uint64_t tphys, int level, uint64_t base)
{
	uint64_t *t = (uint64_t *)(uintptr_t)(hhdm + tphys);

	for (unsigned i = 0; i < 512; i++) {
		uint64_t e = t[i];
		uint64_t va = base | ((uint64_t)i << (12 + 9 * (level - 1)));

		if (!(e & P_))
			continue;
		if (level == 4 && i >= 256)
			va |= 0xFFFF000000000000ull;
		if (level == 1 || (level <= 3 && (e & PS_))) {
			if (va < lo_va || va >= hi_va)
				continue;
			if (e & NX_) {
				was_nx++;
			} else {
				t[i] = e | NX_;     /* one aligned 64-bit store: atomic for the page walker */
				changed++;
			}
		} else {
			walk(e & ADDR_, level - 1, va);
		}
	}
}

int64_t ax_hhdm_enforce_nx(uint64_t hhdm_offset, uint64_t *already_nx)
{
	uint32_t lo, hi;
	uint64_t cr3;

	__asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0xC0000080u));
	if (!(((uint64_t)hi << 32 | lo) & EFER_NXE))
		return -1;
	hhdm = hhdm_offset;
	lo_va = hhdm_offset;
	hi_va = AX_MMIO_BASE;
	changed = 0;
	was_nx = 0;
	__asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
	walk(cr3 & ADDR_, 4, 0);
	ax_tlb_flush_all_local();
	if (already_nx)
		*already_nx = was_nx;
	return changed;
}
