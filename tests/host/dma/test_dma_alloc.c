/* SPDX-License-Identifier: MIT */
/* Host test of kernel/mm/dma.c (T023, L11-W08). Label: host-tested, not run in QEMU.
 * Written against the frozen API in agents/L11/T023-PLAN.md (ax/dma.h).
 *
 * Needs W07's fake physical allocator (tests/host/dma/) which provides
 * ax_page_alloc/ax_page_free/ax_phys_to_virt. Besides those, this test assumes
 * the hooks declared below. If W07 names them differently, only the block
 * marked FAKE HOOKS changes. */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/prctl.h>
#include <ax/dma.h>
#include "dma_stats.h"   /* kernel/mm, W02: stats API, AX_DMA_TABLE_MAX */

/* ---- FAKE HOOKS (assumed, to be confirmed with L11-W07) ---- */
/* Reset the fake to `pages` free 4 KiB pages starting at physical `base`
 * (page aligned). Memory is host-backed; ax_phys_to_virt(phys) is valid. */
extern void     fake_phys_reset(uint64_t base, size_t pages);
extern size_t   fake_phys_free_pages(void);   /* pages currently free */
/* Fill every page handed out later with 0xA5 on free, so a zero-fill bug on
 * reuse is visible. */
extern void     fake_phys_poison_on_free(int on);
extern uint64_t ax_page_alloc(unsigned order, uint32_t flags);
extern void    *ax_phys_to_virt(uint64_t phys);
/* ---- end FAKE HOOKS ---- */

#define PG 4096ull
#define GIB4 (4ull << 30)

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; \
	printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static int all_zero(const void *p, size_t n)
{
	const unsigned char *b = p;
	for (size_t i = 0; i < n; i++)
		if (b[i]) return 0;
	return 1;
}

static void t_alignment(void)
{
	static const size_t al[] = { 0, 1, 2, 8, 16, 64, 512, 4096 };
	static const size_t sz[] = { 1, 7, 64, 100, 4096, 4097, 8192 };
	fake_phys_reset(0x100000, 1024);
	for (size_t i = 0; i < sizeof al / sizeof *al; i++)
		for (size_t j = 0; j < sizeof sz / sizeof *sz; j++) {
			uint64_t ph = 0;
			void *v = ax_dma_alloc(sz[j], al[i], &ph);
			size_t a = al[i] ? al[i] : 1;
			CHECK(v != NULL);
			if (!v) continue;
			CHECK(((uintptr_t)v & (a - 1)) == 0);
			CHECK((ph & (a - 1)) == 0);
			CHECK(ph != 0);
			CHECK(ax_phys_to_virt(ph) == v);   /* virt is the HHDM view of phys */
			ax_dma_free(v, sz[j]);
		}
	CHECK(fake_phys_free_pages() == 1024);       /* nothing leaked */
}

static void t_invalid_args(void)
{
	uint64_t ph = 1234;
	fake_phys_reset(0x100000, 64);
	CHECK(ax_dma_alloc(0, 16, &ph) == NULL);            /* size 0 */
	CHECK(ax_dma_alloc(64, 3, &ph) == NULL);            /* align not power of two */
	CHECK(ax_dma_alloc(64, 6, &ph) == NULL);
	CHECK(ax_dma_alloc(64, 8192, &ph) == NULL);         /* align > 4096 */
	CHECK(ax_dma_alloc(64, 1ull << 20, &ph) == NULL);
	CHECK(ax_dma_alloc((size_t)-1, 16, &ph) == NULL);   /* size overflow */
	CHECK(ax_dma_alloc((size_t)-4096, 4096, &ph) == NULL);
	CHECK(fake_phys_free_pages() == 64);                /* failures leak nothing */
}

static void t_zero_fill(void)
{
	fake_phys_reset(0x100000, 256);
	fake_phys_poison_on_free(1);
	for (int round = 0; round < 3; round++) {
		uint64_t ph;
		size_t n = 70 * 1024;
		void *v = ax_dma_alloc(n, 4096, &ph);
		CHECK(v != NULL);
		if (!v) return;
		CHECK(all_zero(v, n));
		memset(v, 0xFF, n);          /* dirty it so reuse is a real test */
		ax_dma_free(v, n);
	}
	/* small sizes too, including the tail of a partially used page */
	for (size_t n = 1; n <= 8192; n = n * 3 + 1) {
		uint64_t ph;
		void *v = ax_dma_alloc(n, 0, &ph);
		CHECK(v != NULL);
		if (!v) continue;
		CHECK(all_zero(v, n));
		memset(v, 0xFF, n);
		ax_dma_free(v, n);
	}
	fake_phys_poison_on_free(0);
}

static void t_contiguity(void)
{
	/* The phys range [ph, ph+size) must be one contiguous run: every page of
	 * the virt range maps (HHDM) to ph + offset, and writes land there. */
	fake_phys_reset(0x200000, 512);
	size_t n = 200 * 1024;
	uint64_t ph;
	unsigned char *v = ax_dma_alloc(n, 4096, &ph);
	CHECK(v != NULL);
	if (!v) return;
	for (size_t off = 0; off < n; off += PG)
		CHECK(ax_phys_to_virt(ph + off) == (void *)(v + off));
	memset(v, 0x5A, n);
	CHECK(((unsigned char *)ax_phys_to_virt(ph))[n - 1] == 0x5A);
	/* the buffer must be the sole owner of its pages: a second allocation
	 * never overlaps it. */
	uint64_t ph2;
	unsigned char *v2 = ax_dma_alloc(n, 4096, &ph2);
	CHECK(v2 != NULL);
	if (v2) {
		CHECK(ph2 + n <= ph || ph + n <= ph2);
		CHECK(v2 + n <= v || v + n <= v2);
		ax_dma_free(v2, n);
	}
	ax_dma_free(v, n);
}

static void t_virtio_70k(void)
{
	/* L07-W03 virtio-blk: ~70 KiB, align 4096, zeroed, contiguous. */
	fake_phys_reset(0x100000, 512);
	size_t n = 70 * 1024;
	uint64_t ph = 0;
	unsigned char *v = ax_dma_alloc(n, 4096, &ph);
	CHECK(v != NULL);
	if (!v) return;
	CHECK((ph & 4095) == 0);
	CHECK(((uintptr_t)v & 4095) == 0);
	CHECK(all_zero(v, n));
	for (size_t off = 0; off < n; off += PG)
		CHECK(ax_phys_to_virt(ph + off) == (void *)(v + off));
	/* 70 KiB = 18 pages; v1 rounds to order 5 (32 pages) and frees the whole block */
	CHECK(fake_phys_free_pages() <= 512 - 18);
	ax_dma_free(v, n);
	CHECK(fake_phys_free_pages() == 512);
}

static void t_exhaustion(void)
{
	enum { PAGES = 128 };
	void *held[PAGES]; size_t hn = 0;
	fake_phys_reset(0x100000, PAGES);
	/* drain with single-page buffers until NULL */
	for (;;) {
		uint64_t ph;
		void *v = ax_dma_alloc(PG, PG, &ph);
		if (!v) break;
		CHECK(hn < PAGES);
		if (hn >= PAGES) break;
		held[hn++] = v;
	}
	CHECK(hn > 0 && hn <= PAGES);
	/* tracking-table exhaustion may stop us before the pages run out; if the
	 * fake is empty a big request must fail cleanly, never crash or hand out
	 * garbage. */
	uint64_t ph = 77;
	void *big = ax_dma_alloc(70 * 1024, 4096, &ph);
	if (fake_phys_free_pages() < 32)
		CHECK(big == NULL);
	if (big) ax_dma_free(big, 70 * 1024);
	/* after freeing, allocation works again and nothing leaked */
	for (size_t i = 0; i < hn; i++) ax_dma_free(held[i], PG);
	CHECK(fake_phys_free_pages() == PAGES);
	void *again = ax_dma_alloc(70 * 1024, 4096, &ph);
	CHECK(again != NULL);
	if (again) ax_dma_free(again, 70 * 1024);
	CHECK(fake_phys_free_pages() == PAGES);

	/* request larger than the whole fake memory */
	CHECK(ax_dma_alloc((size_t)PAGES * PG * 2, 16, &ph) == NULL);
	CHECK(fake_phys_free_pages() == PAGES);
}

static void t_bad_and_double_free(void)
{
	uint64_t ph;
	fake_phys_reset(0x100000, 256);
	void *a = ax_dma_alloc(8192, 4096, &ph);
	void *b = ax_dma_alloc(8192, 4096, &ph);
	CHECK(a && b);
	if (!a || !b) return;
	size_t before = fake_phys_free_pages();

	ax_dma_free(NULL, 4096);                        /* NULL-safe, no effect */
	CHECK(fake_phys_free_pages() == before);

	ax_dma_free(a, 8192);
	size_t after = fake_phys_free_pages();
	CHECK(after > before);

	ax_dma_free(a, 8192);                           /* double free: rejected */
	CHECK(fake_phys_free_pages() == after);

	ax_dma_free((char *)b + 16, 8192);              /* not a block start */
	CHECK(fake_phys_free_pages() == after);
	ax_dma_free(b, 4096);                           /* size mismatch */
	CHECK(fake_phys_free_pages() == after);
	ax_dma_free((void *)0x1000, 4096);              /* never allocated */
	CHECK(fake_phys_free_pages() == after);

	/* b is still live and still valid after all the rejected frees */
	memset(b, 1, 8192);
	ax_dma_free(b, 8192);
	CHECK(fake_phys_free_pages() == 256);
	ax_dma_free(b, 8192);                           /* and double free again */
	CHECK(fake_phys_free_pages() == 256);

	/* the freed block is reusable exactly once */
	void *c = ax_dma_alloc(8192, 4096, &ph);
	void *d = ax_dma_alloc(8192, 4096, &ph);
	CHECK(c && d && c != d);
	if (c) ax_dma_free(c, 8192);
	if (d) ax_dma_free(d, 8192);
}

static void t_dma32(void)
{
	/* Memory both below and above 4 GiB. Place the fake so that its low
	 * pages sit at 4 GiB - 64 pages, i.e. the 32-bit limit cuts the pool. */
	uint64_t base = GIB4 - 64 * PG;
	fake_phys_reset(base, 192);
	for (int i = 0; i < 8; i++) {
		uint64_t ph = 0;
		size_t n = 8 * PG;
		void *v = ax_dma_alloc_flags(n, PG, AX_DMA_32BIT, &ph);
		if (!v) break;                  /* the pool below 4 GiB ran out: fine */
		CHECK(ph + n <= GIB4);          /* whole buffer under 4 GiB */
		ax_dma_free(v, n);
	}
	/* an allocation that cannot fit under 4 GiB must fail, not spill over */
	uint64_t ph = 0;
	void *v = ax_dma_alloc_flags(128 * PG, PG, AX_DMA_32BIT, &ph);
	if (v) CHECK(ph + 128 * PG <= GIB4);
	if (v) ax_dma_free(v, 128 * PG);

	/* a pool entirely above 4 GiB: DMA32 must fail, plain alloc must work */
	fake_phys_reset(GIB4 + 0x100000, 64);
	ph = 0;
	CHECK(ax_dma_alloc_flags(PG, PG, AX_DMA_32BIT, &ph) == NULL);
	CHECK(fake_phys_free_pages() == 64);
	void *hi = ax_dma_alloc_flags(PG, PG, 0, &ph);
	CHECK(hi != NULL);
	if (hi) { CHECK(ph >= GIB4); ax_dma_free(hi, PG); }

	/* ax_dma_alloc(..) == ax_dma_alloc_flags(..., 0, ..) */
	fake_phys_reset(0x100000, 64);
	uint64_t p1, p2;
	void *x = ax_dma_alloc(PG, PG, &p1);
	void *y = ax_dma_alloc_flags(PG, PG, 0, &p2);
	CHECK(x && y && x != y);
	if (x) ax_dma_free(x, PG);
	if (y) ax_dma_free(y, PG);
}

static struct ax_dma_stats st(void)
{
	struct ax_dma_stats s;
	ax_dma_get_stats(&s);
	return s;
}

static void t_stats_and_limits(void)
{
	/* stats are cumulative across tests, so compare deltas */
	fake_phys_reset(0x100000, 2048);
	struct ax_dma_stats a = st();
	uint64_t bf0 = ax_dma_bad_frees();

	void *v = ax_dma_alloc(70 * 1024, 4096, NULL);       /* phys_out may be NULL */
	CHECK(v != NULL);
	struct ax_dma_stats b = st();
	CHECK(b.allocs == a.allocs + 1 && b.live == a.live + 1);
	CHECK(b.live_pages == a.live_pages + 32);            /* 18 pages -> order 5 */
	ax_dma_free(v, 70 * 1024);
	struct ax_dma_stats c = st();
	CHECK(c.frees == a.frees + 1 && c.live == a.live && c.live_pages == a.live_pages);

	ax_dma_free(v, 70 * 1024);                           /* double free counted once */
	CHECK(ax_dma_bad_frees() == bf0 + 1);
	ax_dma_free(NULL, 16);                               /* NULL not counted */
	CHECK(ax_dma_bad_frees() == bf0 + 1);

	/* failure counter */
	struct ax_dma_stats f0 = st();
	CHECK(ax_dma_alloc(0, 16, NULL) == NULL);
	CHECK(st().failures == f0.failures + 1);
	CHECK(st().allocs == f0.allocs);

	/* order math */
	unsigned o = 99;
	CHECK(ax_dma_order_for(1, &o) == 1 && o == 0);
	CHECK(ax_dma_order_for(4096, &o) == 1 && o == 0);
	CHECK(ax_dma_order_for(4097, &o) == 1 && o == 1);
	CHECK(ax_dma_order_for(70 * 1024, &o) == 1 && o == 5);
	CHECK(ax_dma_order_for(4096ull << 10, &o) == 1 && o == 10);   /* 4 MiB max */
	CHECK(ax_dma_order_for((4096ull << 10) + 1, &o) == 0);
	CHECK(ax_dma_order_for(0, &o) == 0);
	CHECK(ax_dma_order_for((size_t)-1, &o) == 0);

	/* largest block and one byte past it */
	void *big = ax_dma_alloc(4096ull << 10, 4096, NULL);
	CHECK(big != NULL);
	if (big) {
		CHECK(all_zero(big, 4096ull << 10));
		ax_dma_free(big, 4096ull << 10);
	}
	CHECK(ax_dma_alloc((4096ull << 10) + 1, 16, NULL) == NULL);

	/* unknown flag bits are rejected */
	CHECK(ax_dma_alloc_flags(64, 16, 0x80000000u, NULL) == NULL);
	CHECK(ax_dma_alloc_flags(64, 16, 2u, NULL) == NULL);

	/* tracking table: exactly AX_DMA_TABLE_MAX live allocations, then NULL,
	 * and the failed call takes no memory from the PMM */
	fake_phys_reset(0x100000, 2048);
	static void *h[AX_DMA_TABLE_MAX];
	for (int i = 0; i < AX_DMA_TABLE_MAX; i++) {
		h[i] = ax_dma_alloc(64, 16, NULL);
		CHECK(h[i] != NULL);
	}
	size_t free_full = fake_phys_free_pages();
	CHECK(ax_dma_alloc(64, 16, NULL) == NULL);
	CHECK(fake_phys_free_pages() == free_full);
	ax_dma_free(h[10], 64);                               /* one slot back */
	void *again = ax_dma_alloc(64, 16, NULL);
	CHECK(again != NULL);
	h[10] = again;
	for (int i = 0; i < AX_DMA_TABLE_MAX; i++)
		ax_dma_free(h[i], 64);
	CHECK(fake_phys_free_pages() == 2048);
	CHECK(st().live == 0);
}

int main(void)
{
	/* Never leave a core dump or a desktop crash popup: no cores, not dumpable. */
	struct rlimit rl = { 0, 0 };
	setrlimit(RLIMIT_CORE, &rl);
	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
	t_alignment();
	t_invalid_args();
	t_zero_fill();
	t_contiguity();
	t_virtio_70k();
	t_exhaustion();
	t_bad_and_double_free();
	t_dma32();
	t_stats_and_limits();
	printf("dma alloc host tests: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
