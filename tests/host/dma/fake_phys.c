/* SPDX-License-Identifier: MIT */
/* Fake physical allocator + fake ax_translate for host tests of the DMA layer (T023).
 * Implements the declarations of ax/pmm.h and ax/paging.h (agent/L04-combo) that DMA code needs, on a heap arena.
 * NEVER part of the kernel build (kernel/ globs every .c under it; this lives under tests/). */
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/prctl.h>
#include <string.h>
#include <ax/boot.h>
#include <ax/pmm.h>
#include <ax/paging.h>
#include "fake_phys.h"

#define PG AX_PAGE_SIZE
static unsigned char *arena;       /* host backing */
static unsigned char *used;        /* one byte per frame: 0 free, 1 allocated head/body, 2 reserved */
static unsigned char *ord;         /* order of an allocated block, stored at its head frame */
static uint64_t base;              /* phys of frame 0 of the arena */
static size_t npages;
static unsigned fail_n;
static int poison_free;
static uint64_t n_alloc, n_free, n_bad, n_xlate, last_order;
static uint32_t last_flags;
static struct ax_boot_info bi;

/* A host test must never leave a core dump or raise a crash notification. */
void fake_phys_no_core(void)
{
	struct rlimit rl = { 0, 0 };
	setrlimit(RLIMIT_CORE, &rl);
	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
}
/* Runs automatically in every test binary that links this file. */
__attribute__((constructor)) static void fake_phys_ctor(void) { fake_phys_no_core(); }

static void oom(void) { fputs("fake_phys: host out of memory\n", stderr); _exit(1); }

#define MAXMAP 16
static struct { uint64_t virt, phys, len; } maps[MAXMAP];
static int nmaps;

const struct ax_boot_info *ax_boot_info(void) { return &bi; }

void fake_phys_reset(uint64_t phys_base, size_t pages)
{
	free(arena); free(used); free(ord);
	/* page-aligned backing so frame contents behave like real pages */
	if (posix_memalign((void **)&arena, PG, pages * PG)) oom();
	memset(arena, 0, pages * PG);
	used = calloc(pages, 1); ord = calloc(pages, 1);
	if (!used || !ord) oom();
	base = phys_base; npages = pages;
	if (base == 0 && pages) used[0] = 2;          /* frame 0 is never handed out */
	fail_n = 0; poison_free = 0; n_alloc = n_free = n_bad = n_xlate = last_order = 0; last_flags = 0;
	bi.hhdm_offset = (uint64_t)(uintptr_t)arena - base;   /* virt = phys + hhdm_offset (mod 2^64) */
	fake_translate_reset();
}

static int block_free(size_t i, size_t n) { for (size_t k = 0; k < n; k++) if (used[i + k]) return 0; return 1; }

uint64_t ax_page_alloc(unsigned order, uint32_t flags)
{
	n_alloc++; last_order = order; last_flags = flags;
	if (fail_n) { fail_n--; return 0; }
	if (order > AX_PMM_ORDER_MAX || !arena) return 0;
	size_t n = (size_t)1 << order;
	if (n > npages) return 0;
	int low = !!(flags & AX_ALLOC_DMA32), l1m = !!(flags & AX_ALLOC_LOW1M);
	/* natural alignment is relative to PHYSICAL address, so step by the block size on phys */
	size_t found = (size_t)-1;
	for (size_t s = 0; s + n <= npages; s++) {
		size_t i = low || l1m ? s : npages - n - s;          /* DMA32/LOW1M: bottom up; else top down */
		uint64_t ph = base + (uint64_t)i * PG;
		if (ph & ((n * PG) - 1)) continue;
		if (low && ph + n * PG > (1ull << 32)) continue;
		if (l1m && ph + n * PG > (1ull << 20)) continue;
		if (block_free(i, n)) { found = i; break; }
	}
	if (found == (size_t)-1) return 0;
	memset(used + found, 1, n); ord[found] = (unsigned char)order;
	if (flags & AX_ALLOC_ZERO) memset(arena + found * PG, 0, n * PG);
	else memset(arena + found * PG, 0xA5, n * PG);
	return base + (uint64_t)found * PG;
}

void ax_page_free(uint64_t phys, unsigned order)
{
	n_free++;
	if (phys < base || ((phys - base) % PG) || order > AX_PMM_ORDER_MAX) { n_bad++; return; }
	size_t i = (size_t)((phys - base) / PG), n = (size_t)1 << order;
	if (i >= npages || i + n > npages || used[i] != 1 || ord[i] != order) { n_bad++; return; }
	for (size_t k = 0; k < n; k++) if (used[i + k] != 1) { n_bad++; return; }
	memset(used + i, 0, n); ord[i] = 0;
	if (poison_free) memset(arena + i * PG, 0xA5, n * PG);
}

uint64_t ax_pmm_bad_frees(void) { return n_bad; }

void ax_pmm_get_stats(struct ax_pmm_stats *out)
{
	memset(out, 0, sizeof *out);
	out->total_pages = npages;
	out->zone_total[AX_ZONE_NORMAL] = npages;
	out->free_pages[AX_ZONE_NORMAL] = fake_phys_free_pages();
}

/* ax/pmm.h on agent/L04-combo: out-of-line functions (real ones live in kernel/mm/pmm.c).
 * Real ax_phys_to_virt does not range check; ours returns the HHDM-style pointer too. */
/* Declared in ax/pmm.h on combo. 0 before the first fake_phys_reset (like before ax_pmm_init). */
uint64_t ax_pmm_hhdm_offset(void) { return bi.hhdm_offset; }
void *ax_phys_to_virt(uint64_t phys) { return (void *)(uintptr_t)(phys + bi.hhdm_offset); }
uint64_t ax_hhdm_virt_to_phys(const void *virt) { return (uint64_t)(uintptr_t)virt - bi.hhdm_offset; }

/* ---- fake kernel address space ---- */
static struct ax_aspace *kas = (struct ax_aspace *)0x1;   /* opaque token, never dereferenced */
struct ax_aspace *ax_aspace_kernel(void) { return kas; }

int ax_translate(struct ax_aspace *as, uint64_t virt, uint64_t *phys, uint32_t *flags)
{
	n_xlate++;
	if (as != kas) return -2;
	for (int k = 0; k < nmaps; k++)
		if (virt >= maps[k].virt && virt < maps[k].virt + maps[k].len) {
			if (phys) *phys = maps[k].phys + (virt - maps[k].virt);
			if (flags) *flags = AX_MAP_WRITE;
			return 0;
		}
	uint64_t v0 = (uint64_t)(uintptr_t)arena;        /* HHDM arena is mapped too */
	if (virt >= v0 && virt < v0 + npages * PG) {
		if (phys) *phys = base + (virt - v0);
		if (flags) *flags = AX_MAP_WRITE;
		return 0;
	}
	return -2;                                        /* -ENOENT */
}

int fake_translate_map(uint64_t virt, uint64_t phys, size_t len)
{
	if (nmaps >= MAXMAP || (virt | phys | len) & (PG - 1) || !len) return -22;
	maps[nmaps].virt = virt; maps[nmaps].phys = phys; maps[nmaps].len = len; nmaps++;
	return 0;
}
void fake_translate_reset(void) { nmaps = 0; }
uint64_t fake_translate_calls(void) { return n_xlate; }

/* ---- observation ---- */
void fake_phys_poison_on_free(int on) { poison_free = on; }
void fake_phys_fail_next(unsigned n) { fail_n = n; }
void fake_phys_dirty(void)
{ for (size_t i = 0; i < npages; i++) if (!used[i]) memset(arena + i * PG, 0xA5, PG); }
size_t fake_phys_free_pages(void) { size_t c = 0; for (size_t i = 0; i < npages; i++) c += !used[i]; return c; }
size_t fake_phys_total_pages(void) { return npages; }
uint64_t fake_phys_alloc_calls(void) { return n_alloc; }
uint64_t fake_phys_free_calls(void) { return n_free; }
uint64_t fake_phys_last_order(void) { return last_order; }
uint32_t fake_phys_last_flags(void) { return last_flags; }
uint64_t fake_phys_bad_frees(void) { return n_bad; }
int fake_phys_is_allocated(uint64_t phys, unsigned order)
{
	if (phys < base || (phys - base) % PG) return 0;
	size_t i = (size_t)((phys - base) / PG);
	return i < npages && used[i] == 1 && ord[i] == order;
}
void *fake_phys_phys_to_host(uint64_t phys)
{ return phys >= base && phys < base + npages * PG ? arena + (phys - base) : NULL; }
uint64_t fake_phys_host_to_phys(const void *p)
{
	const unsigned char *c = p;
	return c >= arena && c < arena + npages * PG ? base + (uint64_t)(c - arena) : (uint64_t)-1;
}
uint64_t fake_phys_hhdm_offset(void) { return bi.hhdm_offset; }
