/* Host test for kernel/mm/kstack.c on the REAL mapping layer (L04-W10 map.c) and
 * walker (L04-W01 walk.c/pte.c). Only the hardware edges are faked: the PMM
 * (aligned host pages, counted, with an optional limit), the HHDM (offset 0, so
 * "physical" addresses are host pointers), the TLB flush and the aspace
 * accessors. Arena is tiny (-DAX_KSTACK_TEST_SIZE). Host only, not run in QEMU. */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <ax/paging.h>

#ifndef ARENA_PAGES
#error "build with -DAX_KSTACK_TEST_SIZE=(ARENA_PAGES*4096) -DARENA_PAGES=n"
#endif

/* ---- fake PMM ---- */
static long outstanding;          /* pages (4 KiB units) currently allocated */
static long limit = -1;           /* max outstanding, -1 = unlimited */
uint64_t ax_page_alloc(unsigned order, uint32_t flags)
{
	long n = 1L << order;
	if (limit >= 0 && outstanding + n > limit) return 0;
	void *p = aligned_alloc(4096, (size_t)n * 4096);
	if (!p) return 0;
	if (flags & AX_ALLOC_ZERO) memset(p, 0, (size_t)n * 4096);
	outstanding += n;
	return (uint64_t)(uintptr_t)p;
}
void ax_page_free(uint64_t phys, unsigned order)
{
	outstanding -= 1L << order;
	free((void *)(uintptr_t)phys);
}
void *ax_phys_to_virt(uint64_t phys) { return (void *)(uintptr_t)phys; }   /* HHDM offset 0 */

/* Real struct ax_pmm_stats (per-zone ARRAYS, as in ax/pmm.h), so tests written against
 * the scalar shape cannot pass here. All fake frames count as zone 0. */
#define FAKE_TOTAL 100000L
void ax_pmm_get_stats(struct ax_pmm_stats *out)
{
	memset(out, 0, sizeof *out);
	out->total_pages = FAKE_TOTAL;
	out->zone_total[0] = FAKE_TOTAL;
	out->free_pages[0] = (uint64_t)(FAKE_TOTAL - outstanding);
}

/* ---- fake CPU paging features (W05 mm_cpu): cache bits per ax/mm_cpu.h table ---- */
#include <ax/mm_cpu.h>
bool ax_mm_cpu_nx_enabled = true;
static const struct ax_mm_cpu_caps caps = { .nx = true, .pat = true, .pge = true, .phys_bits = 40, .virt_bits = 48 };
const struct ax_mm_cpu_caps *ax_mm_cpu_caps(void) { return &caps; }
uint64_t ax_pte_cache_bits(enum ax_cache_type t, bool large)
{
	(void)large;
	switch (t) { case AX_CACHE_WC: return AX_PTE_PWT; case AX_CACHE_UCMINUS: return AX_PTE_PCD;
	case AX_CACHE_UC: return AX_PTE_PCD | AX_PTE_PWT; default: return 0; }
}

/* ---- fake TLB and address spaces ---- */
static long tlb_flushes;
void ax_tlb_flush_page(uint64_t virt) { (void)virt; tlb_flushes++; }
static uint64_t kroot;
struct ax_aspace *ax_aspace_kernel(void) { return (struct ax_aspace *)&kroot; }
struct ax_aspace *ax_aspace_current(void) { return (struct ax_aspace *)&kroot; }
uint64_t ax_aspace_root_phys(const struct ax_aspace *as) { return *(const uint64_t *)as; }

static int fails;
#define CHECK(name, c) do { if (c) printf("PASS %s\n", name); else { printf("FAIL %s (line %d)\n", name, __LINE__); fails++; } } while (0)

#define PG 4096ull
#ifndef EXHAUST
static int mapped(uint64_t va) { uint64_t p; return ax_translate(ax_aspace_kernel(), va, &p, NULL) == 0; }
#endif

int main(void)
{
	kroot = ax_page_alloc(0, AX_ALLOC_ZERO);
	CHECK("setup_root", kroot != 0);

#ifndef EXHAUST
	/* warm up: first stack creates the PDPT/PD/PT pages for the arena */
	void *w = ax_kstack_alloc(1);
	CHECK("alloc_nonnull", w != NULL);
	ax_kstack_free(w, 1);
	long base = outstanding;

	/* guard page unmapped, every stack page mapped and writable */
	int guards_ok = 1, pages_ok = 1;
	void *st[4]; size_t np[4] = {1, 2, 3, 4};
	for (int i = 0; i < 4; i++) {
		st[i] = ax_kstack_alloc(np[i]);
		if (!st[i]) { guards_ok = pages_ok = 0; continue; }
		uint64_t lo = (uint64_t)(uintptr_t)st[i];
		if (mapped(lo - PG)) guards_ok = 0;                 /* page below must be unmapped */
		for (size_t k = 0; k < np[i]; k++) {
			if (!mapped(lo + k * PG)) pages_ok = 0;
		}
		if (mapped(lo + np[i] * PG)) pages_ok = 0;          /* page above the top is not ours */
	}
	CHECK("guard_page_unmapped", guards_ok);
	CHECK("stack_pages_mapped", pages_ok);

	/* aligned, inside the arena, disjoint including guards, guard not shared */
	int disjoint = 1, aligned = 1, inarena = 1;
	for (int i = 0; i < 4; i++) {
		uint64_t a = (uint64_t)(uintptr_t)st[i];
		if (a & (PG - 1)) aligned = 0;
		if (a - PG < AX_KSTACK_BASE || a + np[i] * PG > AX_KSTACK_BASE + AX_KSTACK_TEST_SIZE) inarena = 0;
		for (int j = i + 1; j < 4; j++) {
			uint64_t b = (uint64_t)(uintptr_t)st[j];
			uint64_t ag = a - PG, ae = a + np[i] * PG, bg = b - PG, be = b + np[j] * PG;
			if (ag < be && bg < ae) disjoint = 0;
		}
	}
	CHECK("page_aligned", aligned);
	CHECK("inside_arena", inarena);
	CHECK("stacks_do_not_overlap", disjoint);

	/* each stack page is backed by its own distinct, writable, non-executable frame
	 * (the VA itself is not host memory, so write through the translated frame) */
	int backed = 1, wx_ok = 1;
	uint64_t seen[16]; int ns = 0;
	for (int i = 0; i < 4; i++) {
		for (size_t k = 0; k < np[i]; k++) {
			uint64_t ph; uint32_t fl;
			if (ax_translate(ax_aspace_kernel(), (uint64_t)(uintptr_t)st[i] + k * PG, &ph, &fl) != 0) { backed = 0; continue; }
			for (int q = 0; q < ns; q++) if (seen[q] == ph) backed = 0;
			seen[ns++] = ph;
			memset((void *)(uintptr_t)ph, 0x5A, PG);
			if (!(fl & AX_MAP_WRITE) || (fl & (AX_MAP_EXEC | AX_MAP_USER))) wx_ok = 0;
		}
	}
	CHECK("pages_backed_by_distinct_frames", backed);
	CHECK("flags_write_noexec_kernel_only", wx_ok);

	for (int i = 0; i < 4; i++) ax_kstack_free(st[i], np[i]);
	CHECK("free_unmaps_everything", !mapped((uint64_t)(uintptr_t)st[0]) && !mapped((uint64_t)(uintptr_t)st[3]));
	CHECK("free_returns_frames", outstanding == base);
	{	/* same comparison the in-kernel suite makes, on the real struct */
		struct ax_pmm_stats a, b;
		ax_pmm_get_stats(&a);
		void *x = ax_kstack_alloc(3);
		ax_pmm_get_stats(&b);
		CHECK("stats_see_allocation", memcmp(a.free_pages, b.free_pages, sizeof a.free_pages) != 0);
		ax_kstack_free(x, 3);
		ax_pmm_get_stats(&b);
		CHECK("stats_balance_after_free", memcmp(a.free_pages, b.free_pages, sizeof a.free_pages) == 0);
	}

	/* VA reuse: same size comes back at the same place */
	void *a1 = ax_kstack_alloc(2); ax_kstack_free(a1, 2);
	void *a2 = ax_kstack_alloc(2);
	CHECK("va_reused_after_free", a1 && a1 == a2);
	ax_kstack_free(a2, 2);

	/* balance over many mixed cycles */
	int cycles_ok = 1;
	for (int c = 0; c < 200; c++) {
		size_t n = 1 + (size_t)(c % 5);
		void *s = ax_kstack_alloc(n);
		if (!s) { cycles_ok = 0; break; }
		ax_kstack_free(s, n);
	}
	CHECK("alloc_free_balance_200_cycles", cycles_ok && outstanding == base);

	/* out of frames: all-or-nothing, VA not lost */
	limit = outstanding + 2;
	void *f = ax_kstack_alloc(4);
	CHECK("pmm_exhausted_returns_null", f == NULL);
	CHECK("pmm_exhausted_leaks_nothing", outstanding == base);
	limit = -1;
	void *g = ax_kstack_alloc(4);
	CHECK("works_after_pmm_recovers", g != NULL);
	ax_kstack_free(g, 4);

	/* argument checks */
	CHECK("zero_pages_rejected", ax_kstack_alloc(0) == NULL);
	CHECK("huge_rejected", ax_kstack_alloc(65) == NULL);
	long before = outstanding;
	ax_kstack_free(NULL, 1);
	ax_kstack_free((void *)0x1000, 1);
	ax_kstack_free((void *)(uintptr_t)(AX_KSTACK_BASE + 123), 1);   /* unaligned */
	CHECK("bad_free_ignored", outstanding == before);
#else
	/* arena exhaustion: 1-page stacks take 2 VA pages each */
	void *s[ARENA_PAGES]; int n = 0;
	while (n < ARENA_PAGES && (s[n] = ax_kstack_alloc(1)) != NULL) n++;
	CHECK("exhaustion_gives_exact_capacity", n == ARENA_PAGES / 2);
	CHECK("exhausted_returns_null", ax_kstack_alloc(1) == NULL);
	ax_kstack_free(s[n / 2], 1);
	void *r = ax_kstack_alloc(1);
	CHECK("freed_slot_reusable_when_full", r == s[n / 2]);
	CHECK("still_full_afterwards", ax_kstack_alloc(1) == NULL);
	for (int i = 0; i < n; i++) ax_kstack_free(i == n / 2 ? r : s[i], 1);
	/* after freeing everything the extents must have merged back: the whole arena
	 * is usable again by one large stack and by the original count of small ones */
	void *two = ax_kstack_alloc(2);
	CHECK("extents_merge_after_free_all", two != NULL);
	ax_kstack_free(two, 2);
	int n2 = 0; void *t2[ARENA_PAGES];
	while (n2 < ARENA_PAGES && (t2[n2] = ax_kstack_alloc(1)) != NULL) n2++;
	CHECK("full_capacity_again_after_merge", n2 == ARENA_PAGES / 2);
	for (int i = 0; i < n2; i++) ax_kstack_free(t2[i], 1);
	/* free out of order to exercise merge with both neighbours */
	void *p1 = ax_kstack_alloc(1), *p2 = ax_kstack_alloc(1), *p3 = ax_kstack_alloc(1), *p4 = ax_kstack_alloc(1);
	ax_kstack_free(p2, 1); ax_kstack_free(p4, 1); ax_kstack_free(p3, 1); ax_kstack_free(p1, 1);
	void *big = ax_kstack_alloc(7);   /* 8 VA pages = all four slots merged */
	CHECK("out_of_order_free_merges", big != NULL && big == p1);
	ax_kstack_free(big, 7);
#endif
	printf("w08_kstack_test%s: %s (%d failures)\n",
#ifdef EXHAUST
	       " (exhaust)",
#else
	       "",
#endif
	       fails ? "FAIL" : "PASS", fails);
	return fails != 0;
}
