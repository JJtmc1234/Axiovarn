/* SPDX-License-Identifier: MIT */
/* tests/host/dma/fuzz_alloc_free.c - randomized alloc/free sequences for kernel/mm/dma.c (L11-W12, T023).
 * Needs a fake PMM providing ax_page_alloc/ax_page_free/ax_phys_to_virt and `void fake_init(void)`
 * (resets the arena), plus FAKE_ARENA_BASE/FAKE_ARENA_END-free design: only the public API is used.
 * Invariants checked after every step: live blocks never overlap, every block is zeroed on alloc,
 * data written survives other alloc/free traffic, DMA32 blocks end <= 4 GiB, align is honoured,
 * bad frees (wrong size, interior, double, unknown) are counted and change nothing, stats agree. */
#include <stdio.h>
#include <unistd.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ax/dma.h>
#include "../../../kernel/mm/dma_stats.h"
#include "fake_phys.h"

/* Never abort: a failed check prints a FAIL line and leaves with a normal exit status (no SIGABRT, no core
 * dump, no desktop crash notification). */
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fflush(stdout); _exit(1); } } while (0)
static void no_cores(void) {
    struct rlimit rl = {0, 0};
    setrlimit(RLIMIT_CORE, &rl);
    prctl(PR_SET_DUMPABLE, 0);
}

#define ARENA_PAGES 8192u                         /* 32 MiB */
#define ARENA_BASE  (0x100000000ull - 16ull * 1024 * 1024)
#define MAXLIVE AX_DMA_TABLE_MAX
struct live { void *v; uint64_t p; size_t sz; uint8_t pat; };
static struct live L[MAXLIVE + 8];
static int nlive;
static uint64_t rng = 88172645463325252ull;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

static uint64_t blk_bytes(size_t sz) { uint64_t b = 4096; while (b < sz) b <<= 1; return b; }
static int overlaps(uint64_t p, size_t sz, int skip) {
    for (int i = 0; i < nlive; i++) if (i != skip) {
        uint64_t a = L[i].p, ae = a + blk_bytes(L[i].sz), e = p + blk_bytes(sz);
        if (p < ae && a < e) return 1; }
    return 0; }
static void check_pattern(struct live *l) {
    unsigned char *c = l->v;
    for (size_t i = 0; i < l->sz; i += 61) CHECK(c[i] == l->pat);
    CHECK(c[l->sz - 1] == l->pat); }

int main(int argc, char **argv) {
    no_cores();
    unsigned long steps = argc > 1 ? strtoul(argv[1], 0, 0) : 200000;
    if (argc > 2) rng ^= strtoull(argv[2], 0, 0) * 0x9E3779B97F4A7C15ull;
    fake_phys_reset(ARENA_BASE, ARENA_PAGES);
    fake_phys_poison_on_free(1);                      /* freed memory is 0xA5: a missing zero-fill is visible */
    fake_phys_dirty();
    struct ax_dma_stats s0, s; ax_dma_get_stats(&s0);
    unsigned long ok = 0, nul = 0, badok = 0;
    for (unsigned long step = 0; step < steps; step++) {
        unsigned r = rnd() % 100;
        if (r < 50) {                                   /* alloc */
            static const size_t sizes[] = {1, 4095, 4096, 4097, 8192, 70 * 1024, 100000, 1 << 20, 4u << 20};
            size_t sz = (rnd() % 4 == 0) ? sizes[rnd() % 9] : 1 + rnd() % 20000;
            size_t al = (size_t)1 << (rnd() % 13);      /* 1..4096 */
            uint32_t fl = (rnd() % 3 == 0) ? AX_DMA_32BIT : 0;
            uint64_t ph = ~0ull;
            void *v = ax_dma_alloc_flags(sz, al, fl, &ph);
            if (!v) { nul++; continue; }
            CHECK(ph != 0 && ph % al == 0 && ph % 4096 == 0);
            if (fl & AX_DMA_32BIT) CHECK(ph + blk_bytes(sz) <= (1ull << 32));
            CHECK(nlive < MAXLIVE && !overlaps(ph, sz, -1));
            { unsigned o = 0; while ((4096ull << o) < sz) o++; CHECK(fake_phys_is_allocated(ph, o)); }
            unsigned char *c = v;                       /* whole block must be zero */
            for (uint64_t i = 0; i < blk_bytes(sz); i += 8) CHECK(*(uint64_t *)(c + i) == 0);
            L[nlive] = (struct live){v, ph, sz, (uint8_t)(1 + rnd() % 250)};
            memset(v, L[nlive].pat, sz); nlive++; ok++;
        } else if (r < 85) {                            /* free a random live block */
            if (!nlive) continue;
            int i = rnd() % nlive; check_pattern(&L[i]);
            ax_dma_free(L[i].v, L[i].sz); L[i] = L[--nlive];
        } else if (r < 95) {                            /* bad frees: must be counted, change nothing */
            struct ax_dma_stats a, b; ax_dma_get_stats(&a);
            int k = rnd() % 4, expect = 1;
            if (k == 0 && nlive) { int i = rnd() % nlive; ax_dma_free(L[i].v, L[i].sz + 1 + rnd() % 4096); }
            else if (k == 1 && nlive) { int i = rnd() % nlive; ax_dma_free((char *)L[i].v + 8, L[i].sz); }
            else if (k == 2) { static char junk[64]; ax_dma_free(junk, 64); }
            else if (k == 3 && nlive) { /* double free */
                int i = rnd() % nlive; void *v = L[i].v; size_t sz = L[i].sz;
                check_pattern(&L[i]); ax_dma_free(v, sz); L[i] = L[--nlive];
                ax_dma_get_stats(&a); ax_dma_free(v, sz); }
            else expect = 0;
            ax_dma_get_stats(&b);
            CHECK(b.bad_frees == a.bad_frees + expect && b.frees == a.frees && b.live == a.live); badok += expect;
        } else {                                        /* invalid args must fail and take nothing */
            uint64_t ph = 0; struct ax_dma_stats a, b; ax_dma_get_stats(&a);
            size_t bad_sz[] = {0, (size_t)-1, (size_t)-1 - 4095, (size_t)-1 - 4096, (8u << 20) + 1, (size_t)1 << 63};
            CHECK(!ax_dma_alloc(bad_sz[rnd() % 6], 1, &ph));
            CHECK(!ax_dma_alloc(4096, 3, &ph) && !ax_dma_alloc(4096, 8192, &ph));
            CHECK(!ax_dma_alloc_flags(4096, 1, 0x80000000u, &ph));
            ax_dma_get_stats(&b); CHECK(b.live == a.live && b.live_pages == a.live_pages);
        }
        if (step % 4096 == 0) {                         /* periodic full verification */
            ax_dma_get_stats(&s); uint64_t pages = 0;
            for (int i = 0; i < nlive; i++) { check_pattern(&L[i]); pages += blk_bytes(L[i].sz) / 4096; }
            CHECK(s.live == (uint64_t)nlive && s.live_pages == pages);
            CHECK(s.allocs - s.frees == s.live);
        }
    }
    while (nlive) { check_pattern(&L[nlive - 1]); ax_dma_free(L[nlive - 1].v, L[nlive - 1].sz); nlive--; }
    ax_dma_get_stats(&s);
    CHECK(s.live == 0 && s.live_pages == 0 && s.allocs == s.frees);
    CHECK(fake_phys_free_pages() == fake_phys_total_pages());   /* nothing leaked */
    CHECK(fake_phys_bad_frees() == 0);                          /* dma.c never forwarded a bad free */
    printf("fuzz_alloc_free: PASS steps=%lu allocs_ok=%lu alloc_fail=%lu bad_frees_checked=%lu\n", steps, ok, nul, badok);
    (void)s0; return 0;
}
