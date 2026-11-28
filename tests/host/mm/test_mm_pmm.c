/* SPDX-License-Identifier: MIT */
#include "../axtest.h"
#ifndef HAVE_PMM
int run_mm_pmm(void) { AXT_BEGIN("host_mm_pmm"); AXT_SKIP("implementation_not_available"); AXT_END(); return 0; }
#else
#include <stdlib.h>
#include <string.h>
#include <ax/pmm.h>
#include "fake_phys.h"

#define MIB (1ull << 20)
#define GIB (1ull << 30)
#define PG  4096ull

/* Layout (physical): LOW1M [0x1000,0x9F000), DMA32 [1M,9M), NORMAL [4G,4G+8M); extra [4G+32M,4G+40M) added later. */
static const struct ax_region R[] = {
    { 0x1000, 0x9F000, AX_ZONE_LOW1M },
    { 1 * MIB, 9 * MIB, AX_ZONE_DMA32 },
    { 4 * GIB, 4 * GIB + 8 * MIB, AX_ZONE_NORMAL },
};
#define NR (sizeof R / sizeof R[0])
#define CAP (4 * GIB + 64 * MIB)
#define EXTRA_B (4 * GIB + 32 * MIB)
#define EXTRA_E (4 * GIB + 40 * MIB)

static int setup(const struct ax_pmm_range *res, size_t nres, const struct ax_region *r, size_t nr, uint64_t cap)
{
    fake_phys_fini();
    if (fake_phys_init(5 * GIB) != 0) return -1;
    for (size_t i = 0; i < nr; i++) fake_phys_back(r[i].base, r[i].end - r[i].base);
    fake_phys_back(EXTRA_B, EXTRA_E - EXTRA_B);
    return ax_pmm_init(r, nr, fake_hhdm_offset(), res, nres, cap);
}
static int in_region(uint64_t pa, uint64_t len)
{
    for (size_t i = 0; i < NR; i++) if (pa >= R[i].base && pa + len <= R[i].end) return 1;
    return 0;
}
static uint64_t alloc_any(void)   /* default zones first, then DMA32-only, then LOW1M-only */
{
    uint64_t p = ax_page_alloc(0, 0);
    if (!p) p = ax_page_alloc(0, AX_ALLOC_DMA32);
    if (!p) p = ax_page_alloc(0, AX_ALLOC_LOW1M);
    return p;
}
static uint64_t sum_free(const struct ax_pmm_stats *s) { return s->free_pages[0] + s->free_pages[1] + s->free_pages[2]; }

static uint64_t lcg = 99;
static uint32_t rnd(void) { lcg = lcg * 6364136223846793005ull + 1442695040888963407ull; return (uint32_t)(lcg >> 33); }

#define MAXLIVE 4096
struct live { uint64_t pa; unsigned order; };

int run_mm_pmm(void)
{
    struct ax_pmm_stats s0, s1;
    AXT_BEGIN("host_mm_pmm");

    /* --- before any init the allocator is inert --- */
    AXT_EQ("pre_init_alloc_returns_0", ax_page_alloc(0, 0), 0);
    AXT_EQ("pre_init_add_region_einval", ax_pmm_add_region(0x100000, 0x200000), AX_PMM_EINVAL);

    /* --- init argument validation --- */
    AXT_EQ("init_null_regions", ax_pmm_init(NULL, 1, 0, NULL, 0, 0), AX_PMM_EINVAL);
    AXT_EQ("init_zero_regions", ax_pmm_init(R, 0, 0, NULL, 0, 0), AX_PMM_EINVAL);
    {
        struct ax_region bad = { 0x1001, 0x3000, AX_ZONE_LOW1M };
        AXT_EQ("init_unaligned_base", ax_pmm_init(&bad, 1, 0, NULL, 0, 0), AX_PMM_EINVAL);
        bad = (struct ax_region){ 0x2000, 0x2000, AX_ZONE_LOW1M };
        AXT_EQ("init_empty_region", ax_pmm_init(&bad, 1, 0, NULL, 0, 0), AX_PMM_EINVAL);
        bad = (struct ax_region){ 0x3000, 0x2000, AX_ZONE_LOW1M };
        AXT_EQ("init_end_below_base", ax_pmm_init(&bad, 1, 0, NULL, 0, 0), AX_PMM_EINVAL);
        struct ax_region ov[2] = { { 1 * MIB, 3 * MIB, AX_ZONE_DMA32 }, { 2 * MIB, 4 * MIB, AX_ZONE_DMA32 } };
        AXT_EQ("init_overlapping_regions", ax_pmm_init(ov, 2, 0, NULL, 0, 0), AX_PMM_EINVAL);
        struct ax_region un[2] = { { 3 * MIB, 4 * MIB, AX_ZONE_DMA32 }, { 1 * MIB, 2 * MIB, AX_ZONE_DMA32 } };
        AXT_EQ("init_unsorted_regions", ax_pmm_init(un, 2, 0, NULL, 0, 0), AX_PMM_EINVAL);
        struct ax_pmm_range many[AX_PMM_MAX_RESERVED + 1];
        memset(many, 0, sizeof many);
        AXT_EQ("init_too_many_reserved", ax_pmm_init(R, NR, 0, many, AX_PMM_MAX_RESERVED + 1, 0), AX_PMM_EINVAL);
        AXT_EQ("init_reserved_null_with_count", ax_pmm_init(R, NR, 0, NULL, 2, 0), AX_PMM_EINVAL);
        AXT_EQ("init_capacity_below_regions", ax_pmm_init(R, NR, 0, NULL, 0, 2 * GIB), AX_PMM_EINVAL);
    }
    AXT_EQ("failed_init_leaves_allocator_inert", ax_page_alloc(0, 0), 0);
    {
        /* one page of RAM cannot hold the metadata for a 4 GiB capacity */
        struct ax_region tiny = { 0x1000, 0x2000, AX_ZONE_LOW1M };
        fake_phys_fini(); fake_phys_init(5 * GIB); fake_phys_back(0x1000, 0x1000);
        AXT_EQ("init_enomem_when_metadata_does_not_fit", ax_pmm_init(&tiny, 1, fake_hhdm_offset(), NULL, 0, 4 * GIB), AX_PMM_ENOMEM);
    }

    /* --- good init and statistics --- */
    AXT_EQ("init_ok", setup(NULL, 0, R, NR, CAP), AX_PMM_OK);
    ax_pmm_get_stats(&s0);
    {
        uint64_t total = (0x9F000 - 0x1000) / PG + 8 * MIB / PG + 8 * MIB / PG;
        AXT_EQ("stats_total_pages", s0.total_pages, total);
        AXT_EQ("stats_zone_total_low1m", s0.zone_total[AX_ZONE_LOW1M], (0x9F000 - 0x1000) / PG);
        AXT_EQ("stats_zone_total_dma32", s0.zone_total[AX_ZONE_DMA32], 8 * MIB / PG);
        AXT_EQ("stats_zone_total_normal", s0.zone_total[AX_ZONE_NORMAL], 8 * MIB / PG);
        AXT_EQ("stats_free_plus_reserved_equals_total", sum_free(&s0) + s0.reserved_pages, s0.total_pages);
        AXT_CHECK("stats_metadata_is_reserved", s0.reserved_pages >= 1);
        AXT_CHECK("stats_free_never_exceeds_zone_total", s0.free_pages[0] <= s0.zone_total[0] && s0.free_pages[1] <= s0.zone_total[1] && s0.free_pages[2] <= s0.zone_total[2]);
    }

    /* --- every order: aligned, in RAM, writable, distinct, content intact; then freed again --- */
    {
        uint64_t got[11]; int ok_align = 1, ok_ram = 1, ok_dist = 1;
        for (unsigned o = 0; o <= AX_PMM_ORDER_MAX; o++) {
            got[o] = ax_page_alloc(o, 0);
            if (!got[o]) { ok_ram = 0; continue; }
            if (got[o] & ((PG << o) - 1)) ok_align = 0;
            if (!in_region(got[o], PG << o)) ok_ram = 0;
            memset(fake_p2v(got[o]), (int)(0x40 + o), PG << o);
            for (unsigned p = 0; p < o; p++) if (got[p] && got[o] < got[p] + (PG << p) && got[p] < got[o] + (PG << o)) ok_dist = 0;
        }
        AXT_CHECK("orders_0_to_10_all_succeed_inside_ram", ok_ram);
        AXT_CHECK("orders_naturally_aligned", ok_align);
        AXT_CHECK("orders_do_not_overlap", ok_dist);
        int ok_c = 1; for (unsigned o = 0; o <= AX_PMM_ORDER_MAX; o++) if (got[o] && !fake_phys_all_equal(got[o], PG << o, (uint8_t)(0x40 + o))) ok_c = 0;
        AXT_CHECK("orders_contents_intact", ok_c);
        ax_pmm_get_stats(&s1);
        AXT_EQ("stats_free_dropped_by_alloc_total", s0.free_pages[0] + s0.free_pages[1] + s0.free_pages[2] - sum_free(&s1), 2047);
        for (unsigned o = 0; o <= AX_PMM_ORDER_MAX; o++) if (got[o]) ax_page_free(got[o], o);
        ax_pmm_get_stats(&s1);
        AXT_CHECK("stats_restored_after_free", memcmp(s0.free_pages, s1.free_pages, sizeof s0.free_pages) == 0);
        AXT_EQ("clean_run_no_bad_frees", ax_pmm_bad_frees(), 0);
    }
    AXT_EQ("order_11_rejected", ax_page_alloc(11, 0), 0);
    AXT_EQ("order_huge_rejected", ax_page_alloc(1000, 0), 0);
    AXT_CHECK("frame0_never_allocated", ({ int ok = 1; for (int i = 0; i < 50; i++) { uint64_t p = ax_page_alloc(0, AX_ALLOC_LOW1M); if (p == 0) { ok = 0; break; } ax_page_free(p, 0); } ok; }));

    /* --- zones --- */
    {
        uint64_t l = ax_page_alloc(0, AX_ALLOC_LOW1M), d = ax_page_alloc(0, AX_ALLOC_DMA32), n = ax_page_alloc(0, 0);
        AXT_CHECK("flag_low1m_below_1m_and_not_frame0", l >= PG && l < 1 * MIB);
        AXT_CHECK("flag_dma32_in_1m_to_4g", d >= 1 * MIB && d < 4 * GIB);
        AXT_CHECK("default_prefers_normal_zone", n >= 4 * GIB);
        ax_page_free(l, 0); ax_page_free(d, 0); ax_page_free(n, 0);
    }
    {
        /* exhaust LOW1M: later LOW1M requests fail rather than falling back */
        static uint64_t lows[512]; unsigned nl = 0; uint64_t p;
        while (nl < 512 && (p = ax_page_alloc(0, AX_ALLOC_LOW1M)) != 0) lows[nl++] = p;
        AXT_EQ("low1m_holds_exactly_its_pages", nl, (0x9F000 - 0x1000) / PG);   /* 158 pages: frame 0 is not part of the region */
        AXT_EQ("low1m_exhausted_returns_0", ax_page_alloc(0, AX_ALLOC_LOW1M), 0);
        AXT_CHECK("default_alloc_never_takes_low1m", ({ int ok = 1; for (int i = 0; i < 200; i++) { uint64_t q = ax_page_alloc(0, 0); if (q && q < 1 * MIB) ok = 0; if (q) ax_page_free(q, 0); } ok; }));
        for (unsigned i = 0; i < nl; i++) ax_page_free(lows[i], 0);
    }
    {
        /* DMA32 flag must not spill into NORMAL */
        static uint64_t ds[4096]; unsigned nd = 0; uint64_t p;
        while (nd < 4096 && (p = ax_page_alloc(0, AX_ALLOC_DMA32)) != 0) { ds[nd++] = p; if (p >= 4 * GIB) break; }
        AXT_CHECK("dma32_flag_never_returns_normal", ({ int ok = 1; for (unsigned i = 0; i < nd; i++) if (ds[i] >= 4 * GIB || ds[i] < 1 * MIB) ok = 0; ok; }));
        AXT_EQ("dma32_exhausted_returns_0", ax_page_alloc(0, AX_ALLOC_DMA32), 0);
        AXT_CHECK("default_alloc_still_works_from_normal", ({ uint64_t q = ax_page_alloc(0, 0); int ok = q >= 4 * GIB; ax_page_free(q, 0); ok; }));
        for (unsigned i = 0; i < nd; i++) ax_page_free(ds[i], 0);
    }

    /* --- ZERO flag over dirty RAM --- */
    {
        for (size_t i = 0; i < NR; i++) fake_phys_fill(R[i].base, R[i].end - R[i].base, 0xAA);
        /* metadata lives in managed RAM and was just overwritten: re-init for a clean allocator */
        setup(NULL, 0, R, NR, CAP);
        int ok = 1;
        for (unsigned o = 0; o <= 4; o++) {
            uint64_t p = ax_page_alloc(o, AX_ALLOC_ZERO | AX_ALLOC_DMA32);
            if (!p) { ok = 0; continue; }
            memset(fake_p2v(p), 0xAA, PG << o);
            ax_page_free(p, o);
            p = ax_page_alloc(o, AX_ALLOC_ZERO | AX_ALLOC_DMA32);
            if (!p || !fake_phys_all_equal(p, PG << o, 0)) ok = 0;
            ax_page_free(p, o);
        }
        AXT_CHECK("zero_flag_zeroes_every_order_even_when_reused_dirty", ok);
    }

    /* --- exhaustion, uniqueness, content, coalescing back to order 10 --- */
    {
        setup(NULL, 0, R, NR, CAP);
        ax_pmm_get_stats(&s0);
        uint64_t nfree = sum_free(&s0);
        uint64_t *pa = malloc(sizeof(uint64_t) * (nfree + 8)); uint64_t n = 0, p;
        while (n < nfree + 4 && (p = alloc_any()) != 0) {
            pa[n++] = p; *(uint64_t *)fake_p2v(p) = p ^ 0x5A5A5A5A5A5A5A5Aull;
        }
        AXT_EQ("exhaustion_count_equals_free_pages", n, nfree);
        ax_pmm_get_stats(&s1);
        AXT_EQ("exhausted_stats_zero_free", sum_free(&s1), 0);
        int dup = 0, bad = 0, damaged = 0;
        for (uint64_t i = 0; i < n; i++) {
            if (!in_region(pa[i], PG) || pa[i] == 0) bad++;
            if (*(uint64_t *)fake_p2v(pa[i]) != (pa[i] ^ 0x5A5A5A5A5A5A5A5Aull)) damaged++;
        }
        { /* uniqueness via sort-free check: mark in a bitmap over the three regions */
            static uint8_t seen[(8 * MIB / PG) * 2 + 256]; memset(seen, 0, sizeof seen);
            for (uint64_t i = 0; i < n; i++) {
                uint64_t idx = pa[i] >= 4 * GIB ? (pa[i] - 4 * GIB) / PG + 2048 : pa[i] >= 1 * MIB ? (pa[i] - 1 * MIB) / PG : 4096 + pa[i] / PG;
                if (seen[idx]++) dup++;
            }
        }
        AXT_EQ("exhaustion_no_duplicate_frames", dup, 0);
        AXT_EQ("exhaustion_all_frames_are_managed_ram", bad, 0);
        AXT_EQ("exhaustion_no_frame_overwritten_metadata_or_double_alloc", damaged, 0);
        for (uint64_t i = 0; i < n; i++) ax_page_free(pa[i], 0);
        free(pa);
        ax_pmm_get_stats(&s1);
        AXT_CHECK("free_all_restores_stats", memcmp(s0.free_pages, s1.free_pages, sizeof s0.free_pages) == 0);
        AXT_EQ("free_all_no_bad_frees", ax_pmm_bad_frees(), 0);
        /* fully coalesced: both NORMAL 4 MiB blocks and one DMA32 block come back at order 10 */
        uint64_t a = ax_page_alloc(10, 0), b = ax_page_alloc(10, 0), c = ax_page_alloc(10, AX_ALLOC_DMA32);
        AXT_CHECK("coalesced_back_to_order10_normal", a >= 4 * GIB && b >= 4 * GIB && a != b);
        AXT_CHECK("coalesced_back_to_order10_dma32", c >= 1 * MIB && c < 4 * GIB);
        ax_page_free(a, 10); ax_page_free(b, 10); ax_page_free(c, 10);
    }

    /* --- buddy behaviour --- */
    {
        setup(NULL, 0, R, NR, CAP);
        uint64_t a = ax_page_alloc(0, AX_ALLOC_DMA32), b = ax_page_alloc(0, AX_ALLOC_DMA32);
        AXT_CHECK("two_order0_allocs_come_from_one_buddy_pair_or_adjacent", a != b);
        ax_page_free(a, 0); ax_page_free(b, 0);
        uint64_t big = ax_page_alloc(10, AX_ALLOC_DMA32); AXT_CHECK("order10_available_after_freeing_pair", big != 0);
        ax_page_free(big, 10);
        uint64_t x = ax_page_alloc(1, 0); uint64_t y = ax_page_alloc(1, 0);
        ax_page_free(x, 1); AXT_EQ("freed_block_reused_first", ax_page_alloc(1, 0), x);
        ax_page_free(x, 1); ax_page_free(y, 1);
    }

    /* --- misuse of free: rejected, counted, state unchanged --- */
    {
        setup(NULL, 0, R, NR, CAP);
        uint64_t b0 = ax_pmm_bad_frees(); ax_pmm_get_stats(&s0);
        uint64_t p = ax_page_alloc(2, 0);
        ax_page_free(0, 0);                       AXT_EQ("free_frame0_counted", ax_pmm_bad_frees(), b0 + 1);
        ax_page_free(p + 1, 2);                   AXT_EQ("free_unaligned_counted", ax_pmm_bad_frees(), b0 + 2);
        ax_page_free(p + PG, 2);                  AXT_EQ("free_misaligned_for_order_counted", ax_pmm_bad_frees(), b0 + 3);
        ax_page_free(p, 11);                      AXT_EQ("free_order_gt_max_counted", ax_pmm_bad_frees(), b0 + 4);
        ax_page_free(CAP, 0);                     AXT_EQ("free_beyond_capacity_counted", ax_pmm_bad_frees(), b0 + 5);
        ax_pmm_get_stats(&s1);
        AXT_EQ("rejected_frees_do_not_change_free_count", sum_free(&s1), sum_free(&s0) - 4);
        ax_page_free(p, 2);                       AXT_EQ("good_free_not_counted_bad", ax_pmm_bad_frees(), b0 + 5);
        ax_page_free(p, 2);                       AXT_EQ("double_free_counted", ax_pmm_bad_frees(), b0 + 6);
        ax_pmm_get_stats(&s1);
        AXT_EQ("double_free_does_not_inflate_free_count", sum_free(&s1), sum_free(&s0));
        uint64_t q = ax_page_alloc(0, 0); ax_page_free(q, 0);
        ax_page_free(q, 0);                       AXT_EQ("double_free_order0_counted", ax_pmm_bad_frees(), b0 + 7);
        /* freeing a larger block over a freed (free) piece: overlap with free memory */
        uint64_t r = ax_page_alloc(1, 0);
        ax_page_free(r, 0);                       /* wrong order: frees only the first page (caller bug the PMM cannot see) */
        ax_page_free(r, 1);                       /* now overlaps a free page */
        AXT_CHECK("free_over_already_free_subpage_detected", ax_pmm_bad_frees() == b0 + 8);
        ax_pmm_get_stats(&s1);
        AXT_CHECK("free_over_free_subpage_does_not_inflate_free_count", sum_free(&s1) <= s0.free_pages[0] + s0.free_pages[1] + s0.free_pages[2]);
    }

    /* --- reserved ranges --- */
    {
        struct ax_pmm_range res[] = { { 2 * MIB + 100, 3 * PG }, { 4 * MIB, 4 * MIB } /* 4M..8M */, { 20 * GIB, PG } /* outside any region */ };
        AXT_EQ("init_with_reserved_ok", setup(res, 3, R, NR, CAP), AX_PMM_OK);
        ax_pmm_get_stats(&s1);
        /* [2M+100, 2M+100+12288) aligned outward = [2M, 2M+16K) = 4 pages; [4M,8M)=1024 pages */
        AXT_CHECK("reserved_pages_counted_at_least_ranges", s1.reserved_pages >= 4 + 1024);
        AXT_EQ("reserved_keeps_total_pages", s1.total_pages, s0.total_pages);
        AXT_EQ("reserved_free_plus_reserved_equals_total", sum_free(&s1) + s1.reserved_pages, s1.total_pages);
        uint64_t *a = malloc(sizeof(uint64_t) * 5000); unsigned n = 0; uint64_t p; int viol = 0;
        while (n < 5000 && (p = ax_page_alloc(0, AX_ALLOC_DMA32)) != 0) {
            a[n++] = p;
            if ((p >= 2 * MIB && p < 2 * MIB + 4 * PG) || (p >= 4 * MIB && p < 8 * MIB)) viol++;
        }
        AXT_EQ("reserved_ranges_never_handed_out", viol, 0);
        AXT_CHECK("unreserved_dma32_still_allocatable", n > 100);
        for (unsigned i = 0; i < n; i++) ax_page_free(a[i], 0);
        free(a);
        /* big blocks must also avoid reserved memory */
        int v2 = 0; uint64_t blk[8]; unsigned nb = 0;
        while (nb < 8 && (p = ax_page_alloc(8, AX_ALLOC_DMA32)) != 0) { blk[nb++] = p; if (p < 8 * MIB && p + (PG << 8) > 4 * MIB) v2++; }
        AXT_EQ("reserved_ranges_avoided_by_large_blocks", v2, 0);
        for (unsigned i = 0; i < nb; i++) ax_page_free(blk[i], 8);

        struct ax_pmm_range ov[] = { { 3 * MIB, 2 * PG }, { 3 * MIB + PG, 4 * PG }, { 3 * MIB + 5 * PG, PG } };  /* overlapping + adjacent: merge */
        AXT_EQ("overlapping_reserved_ranges_ok", setup(ov, 3, R, NR, CAP), AX_PMM_OK);
        ax_pmm_get_stats(&s1);
        AXT_CHECK("overlapping_reserved_counted_once", s1.reserved_pages >= 6 && sum_free(&s1) + s1.reserved_pages == s1.total_pages);
        struct ax_pmm_range zero = { 5 * MIB, 0 };
        AXT_EQ("zero_length_reserved_ignored", setup(&zero, 1, R, NR, CAP), AX_PMM_OK);
        ax_pmm_get_stats(&s0);
        AXT_EQ("zero_length_reserved_reserves_nothing_extra", sum_free(&s0) + s0.reserved_pages, s0.total_pages);
    }

    /* --- add_region --- */
    {
        setup(NULL, 0, R, NR, CAP);
        ax_pmm_get_stats(&s0);
        AXT_EQ("add_unaligned_einval", ax_pmm_add_region(EXTRA_B + 1, EXTRA_E), AX_PMM_EINVAL);
        AXT_EQ("add_empty_einval", ax_pmm_add_region(EXTRA_B, EXTRA_B), AX_PMM_EINVAL);
        AXT_EQ("add_reversed_einval", ax_pmm_add_region(EXTRA_E, EXTRA_B), AX_PMM_EINVAL);
        AXT_EQ("add_beyond_capacity_einval", ax_pmm_add_region(CAP, CAP + 2 * MIB), AX_PMM_EINVAL);
        AXT_EQ("add_crossing_zone_boundary_einval", ax_pmm_add_region(4 * GIB - MIB, 4 * GIB + MIB), AX_PMM_EINVAL);
        ax_pmm_get_stats(&s1);
        AXT_CHECK("rejected_adds_change_nothing", memcmp(&s0, &s1, sizeof s0) == 0);
        AXT_EQ("add_valid_ok", ax_pmm_add_region(EXTRA_B, EXTRA_E), AX_PMM_OK);
        ax_pmm_get_stats(&s1);
        AXT_EQ("add_total_pages_grew", s1.total_pages - s0.total_pages, 8 * MIB / PG);
        AXT_EQ("add_zone_total_normal_grew", s1.zone_total[AX_ZONE_NORMAL] - s0.zone_total[AX_ZONE_NORMAL], 8 * MIB / PG);
        AXT_EQ("add_free_normal_grew", s1.free_pages[AX_ZONE_NORMAL] - s0.free_pages[AX_ZONE_NORMAL], 8 * MIB / PG);
        uint64_t seen_extra = 0, p; static uint64_t keep[4096]; unsigned nk = 0;
        while (nk < 4096 && (p = ax_page_alloc(0, 0)) != 0) { keep[nk++] = p; if (p >= EXTRA_B && p < EXTRA_E) seen_extra++; }
        AXT_EQ("added_region_fully_allocatable", seen_extra, 8 * MIB / PG);
        for (unsigned i = 0; i < nk; i++) ax_page_free(keep[i], 0);
    }

    /* --- randomised model: alloc/free mixes of all orders against an ownership map --- */
    {
        AXT_EQ("random_setup_ok", setup(NULL, 0, R, NR, CAP), AX_PMM_OK);
        ax_pmm_get_stats(&s0);
        static struct live L[MAXLIVE]; unsigned nl = 0; int overlap = 0, misalign = 0, outside = 0, damaged = 0;
        static uint8_t own[(8 * MIB / PG) * 2 + 4096];     /* DMA32 pages, NORMAL pages, LOW1M pages */
        memset(own, 0, sizeof own);
        #define OIDX(pa) ((pa) >= 4 * GIB ? ((pa) - 4 * GIB) / PG + 2048 : (pa) >= 1 * MIB ? ((pa) - 1 * MIB) / PG : 4096 + (pa) / PG)
        for (int i = 0; i < 40000; i++) {
            if (nl && (rnd() % 100 < 45 || nl == MAXLIVE)) {
                unsigned k = rnd() % nl;
                uint64_t *w = fake_p2v(L[k].pa);
                if (w[0] != L[k].pa * 3 + L[k].order || w[(PG << L[k].order) / 8 - 1] != L[k].pa * 5) damaged++;
                for (uint64_t pg = 0; pg < (1ull << L[k].order); pg++) own[OIDX(L[k].pa + pg * PG)] = 0;
                ax_page_free(L[k].pa, L[k].order);
                L[k] = L[--nl];
            } else {
                unsigned o = rnd() % 100 < 70 ? rnd() % 3 : rnd() % 8;
                uint32_t fl = rnd() % 3 == 0 ? AX_ALLOC_DMA32 : rnd() % 17 == 0 ? AX_ALLOC_LOW1M : 0;
                uint64_t p = ax_page_alloc(o, fl);
                if (!p) continue;
                if (p & ((PG << o) - 1)) misalign++;
                if (!in_region(p, PG << o)) { outside++; continue; }
                for (uint64_t pg = 0; pg < (1ull << o); pg++) { if (own[OIDX(p + pg * PG)]++) overlap++; }
                uint64_t *w = fake_p2v(p);
                w[0] = p * 3 + o; w[(PG << o) / 8 - 1] = p * 5;
                L[nl].pa = p; L[nl].order = o; nl++;
            }
        }
        AXT_EQ("random_no_overlapping_allocations", overlap, 0);
        AXT_EQ("random_all_blocks_naturally_aligned", misalign, 0);
        AXT_EQ("random_all_blocks_inside_managed_ram", outside, 0);
        AXT_EQ("random_block_contents_never_damaged", damaged, 0);
        for (unsigned i = 0; i < nl; i++) ax_page_free(L[i].pa, L[i].order);
        ax_pmm_get_stats(&s1);
        AXT_CHECK("random_free_all_restores_stats", memcmp(s0.free_pages, s1.free_pages, sizeof s0.free_pages) == 0);
        AXT_EQ("random_no_bad_frees", ax_pmm_bad_frees(), 0);
        uint64_t a = ax_page_alloc(10, 0), b = ax_page_alloc(10, 0), c = ax_page_alloc(10, AX_ALLOC_DMA32);
        AXT_CHECK("random_full_coalescing_back_to_order10", a && b && c);
    }

    /* --- re-init resets everything --- */
    {
        setup(NULL, 0, R, NR, CAP);
        uint64_t p = ax_page_alloc(0, 0); (void)p;
        ax_page_free(0, 0);
        setup(NULL, 0, R, NR, CAP);
        AXT_EQ("reinit_clears_bad_free_counter", ax_pmm_bad_frees(), 0);
        ax_pmm_get_stats(&s1);
        AXT_EQ("reinit_restores_free_count", sum_free(&s1) + s1.reserved_pages, s1.total_pages);
    }
    fake_phys_fini();
    AXT_END();
    return axt.fail ? 1 : 0;
}
#endif
