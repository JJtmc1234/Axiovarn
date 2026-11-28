/* SPDX-License-Identifier: GPL-3.0-only */
/* Physical memory manager: bitmap buddy allocator. Owner: L04-W04 (T005).
 *
 * For each order o (0..10) one bit per aligned block of 2^o pages says "this
 * block is free and is not part of a larger free block". Blocks never span a
 * zone boundary (LOW1M < 1 MiB <= DMA32 < 4 GiB <= NORMAL), so a zone is just
 * a block-index window. Metadata lives in the managed memory itself, reached
 * through the HHDM. No libc, no asm, no locks (see ax/pmm.h). */
#include <ax/pmm.h>

#define PFN_1M   256ull
#define PFN_4G   (1ull << 20)
#define NO_BIT   (~0ull)

struct pmm {
    uint64_t hhdm;
    uint64_t max_pfn;                    /* exclusive */
    uint64_t *map[AX_PMM_ORDER_MAX + 1]; /* free bitmaps */
    uint64_t nblocks[AX_PMM_ORDER_MAX + 1];
    struct ax_pmm_range res[AX_PMM_MAX_RESERVED + 1]; /* +1 = own metadata */
    size_t nres;
    struct ax_pmm_stats st;
    uint64_t bad_frees;
    int ready;
};
static struct pmm P;

static inline uint64_t *virt(uint64_t phys) { return (uint64_t *)(uintptr_t)(phys + P.hhdm); }

static int zone_of(uint64_t pfn)
{
    return pfn < PFN_1M ? AX_ZONE_LOW1M : pfn < PFN_4G ? AX_ZONE_DMA32 : AX_ZONE_NORMAL;
}
/* A block of 2^o pages at pfn lies in one zone. */
static int block_in_one_zone(uint64_t pfn, unsigned o)
{
    return zone_of(pfn) == zone_of(pfn + (1ull << o) - 1);
}

static inline int bit_get(unsigned o, uint64_t i) { return (P.map[o][i >> 6] >> (i & 63)) & 1; }
static inline void bit_set(unsigned o, uint64_t i) { P.map[o][i >> 6] |= 1ull << (i & 63); }
static inline void bit_clr(unsigned o, uint64_t i) { P.map[o][i >> 6] &= ~(1ull << (i & 63)); }

/* First set bit in [lo, hi) of order o, or NO_BIT. */
static uint64_t bit_find(unsigned o, uint64_t lo, uint64_t hi)
{
    while (lo < hi) {
        uint64_t w = P.map[o][lo >> 6] >> (lo & 63);
        if (w) {
            uint64_t i = lo + (uint64_t)__builtin_ctzll(w);
            return i < hi ? i : NO_BIT;
        }
        lo = (lo | 63) + 1;
    }
    return NO_BIT;
}

/* Put a block on the free structure, merging with free buddies. */
static void block_free(uint64_t pfn, unsigned o)
{
    while (o < AX_PMM_ORDER_MAX) {
        uint64_t idx = pfn >> o, buddy = idx ^ 1;
        uint64_t merged_pfn = (idx & ~1ull) << o;
        if (buddy >= P.nblocks[o] || !bit_get(o, buddy) || !block_in_one_zone(merged_pfn, o + 1))
            break;
        bit_clr(o, buddy);
        pfn = merged_pfn;
        o++;
    }
    bit_set(o, pfn >> o);
}

/* Free pfn range [s,e) (already known free of reservations) as maximal blocks. */
static void segment_free(uint64_t s, uint64_t e)
{
    if (s == 0) s = 1; /* frame 0 is never handed out */
    while (s < e) {
        unsigned o = AX_PMM_ORDER_MAX;
        while (o && ((s & ((1ull << o) - 1)) || s + (1ull << o) > e || !block_in_one_zone(s, o)))
            o--;
        block_free(s, o);
        P.st.free_pages[zone_of(s)] += 1ull << o;
        s += 1ull << o;
    }
}

/* Free [base,end) physical, skipping reserved ranges. */
static void range_free(uint64_t base, uint64_t end)
{
    uint64_t cur = base;
    while (cur < end) {
        uint64_t stop = end;
        int skipped = 0;
        for (size_t i = 0; i < P.nres; i++) {
            uint64_t rb = P.res[i].base, re = P.res[i].base + P.res[i].len;
            if (rb <= cur && cur < re) { cur = re < end ? re : end; skipped = 1; break; }
            if (rb > cur && rb < stop) stop = rb;
        }
        if (skipped) continue;
        segment_free(cur >> AX_PMM_PAGE_SHIFT, stop >> AX_PMM_PAGE_SHIFT);
        cur = stop;
    }
}

static uint64_t pages_in(uint64_t base, uint64_t end) { return (end - base) >> AX_PMM_PAGE_SHIFT; }

/* Pages of [base,end) covered by reserved ranges (res[] entries never overlap each other). */
static uint64_t reserved_in(uint64_t base, uint64_t end)
{
    uint64_t n = 0;
    for (size_t i = 0; i < P.nres; i++) {
        uint64_t rb = P.res[i].base, re = rb + P.res[i].len;
        if (rb < base) rb = base;
        if (re > end) re = end;
        if (rb < re) n += pages_in(rb, re);
    }
    return n;
}

static uint64_t meta_bytes(uint64_t max_pfn, uint64_t *nblocks)
{
    uint64_t total = 0;
    for (unsigned o = 0; o <= AX_PMM_ORDER_MAX; o++) {
        uint64_t nb = (max_pfn >> o) + 1;
        if (nblocks) nblocks[o] = nb;
        total += ((nb + 63) / 64) * 8;
    }
    return (total + AX_PMM_PAGE_SIZE - 1) & ~(AX_PMM_PAGE_SIZE - 1);
}

int ax_pmm_init(const struct ax_region *regions, size_t nregions, uint64_t hhdm_offset,
                const struct ax_pmm_range *reserved, size_t nreserved, uint64_t capacity_end)
{
    /* volatile: keep the compiler from turning this into a memset call (no libc here) */
    for (volatile uint8_t *z = (volatile uint8_t *)&P; z < (volatile uint8_t *)(&P + 1); z++) *z = 0;
    if (!regions || !nregions || nreserved > AX_PMM_MAX_RESERVED || (nreserved && !reserved))
        return AX_PMM_EINVAL;
    P.hhdm = hhdm_offset;

    uint64_t end_max = 0;
    for (size_t i = 0; i < nregions; i++) {
        const struct ax_region *r = &regions[i];
        if ((r->base | r->end) & (AX_PMM_PAGE_SIZE - 1) || r->end <= r->base)
            return AX_PMM_EINVAL;
        if (i && r->base < regions[i - 1].end) return AX_PMM_EINVAL; /* sorted, no overlap */
        if (r->end > end_max) end_max = r->end;
    }
    if (capacity_end && capacity_end < end_max) return AX_PMM_EINVAL;
    if (capacity_end) end_max = capacity_end;
    end_max = (end_max + AX_PMM_PAGE_SIZE - 1) & ~(AX_PMM_PAGE_SIZE - 1);
    P.max_pfn = end_max >> AX_PMM_PAGE_SHIFT;

    /* Reserved ranges, page-aligned outward, kept non-overlapping by merging into a sorted list. */
    for (size_t i = 0; i < nreserved; i++) {
        if (!reserved[i].len) continue;
        uint64_t b = reserved[i].base & ~(AX_PMM_PAGE_SIZE - 1);
        uint64_t e = (reserved[i].base + reserved[i].len + AX_PMM_PAGE_SIZE - 1) & ~(AX_PMM_PAGE_SIZE - 1);
        size_t j = P.nres;
        while (j && P.res[j - 1].base > b) { P.res[j] = P.res[j - 1]; j--; }
        P.res[j].base = b; P.res[j].len = e - b; P.nres++;
        /* merge with neighbours */
        for (size_t k = 0; k + 1 < P.nres; ) {
            uint64_t ae = P.res[k].base + P.res[k].len;
            if (ae >= P.res[k + 1].base) {
                uint64_t be = P.res[k + 1].base + P.res[k + 1].len;
                if (be > ae) P.res[k].len = be - P.res[k].base;
                for (size_t m = k + 1; m + 1 < P.nres; m++) P.res[m] = P.res[m + 1];
                P.nres--;
            } else k++;
        }
    }

    /* Place the metadata: first fit in a region >= 1 MiB (else any), jumping over reserved ranges. */
    uint64_t need = meta_bytes(P.max_pfn, P.nblocks), meta = 0;
    for (int pass = 0; pass < 2 && !meta; pass++) {
        for (size_t i = 0; i < nregions && !meta; i++) {
            uint64_t cand = regions[i].base;
            if (pass == 0 && cand < (PFN_1M << AX_PMM_PAGE_SHIFT)) continue;
            for (;;) {
                if (cand + need > regions[i].end) break;
                int moved = 0;
                for (size_t k = 0; k < P.nres; k++) {
                    uint64_t rb = P.res[k].base, re = rb + P.res[k].len;
                    if (cand < re && cand + need > rb) { cand = re; moved = 1; }
                }
                if (!moved) { meta = cand; break; }
            }
        }
    }
    if (!meta) return AX_PMM_ENOMEM;

    /* Zero metadata, then record it as a reserved range. */
    uint64_t *w = virt(meta);
    for (uint64_t i = 0; i < need / 8; i++) w[i] = 0;
    uint64_t off = 0;
    for (unsigned o = 0; o <= AX_PMM_ORDER_MAX; o++) {
        P.map[o] = (uint64_t *)((uint8_t *)w + off);
        off += ((P.nblocks[o] + 63) / 64) * 8;
    }
    {
        size_t j = P.nres;
        while (j && P.res[j - 1].base > meta) { P.res[j] = P.res[j - 1]; j--; }
        P.res[j].base = meta; P.res[j].len = need; P.nres++;
    }

    for (size_t i = 0; i < nregions; i++) {
        P.st.total_pages += pages_in(regions[i].base, regions[i].end);
        P.st.zone_total[zone_of(regions[i].base >> AX_PMM_PAGE_SHIFT)] += pages_in(regions[i].base, regions[i].end);
        P.st.reserved_pages += reserved_in(regions[i].base, regions[i].end);
        range_free(regions[i].base, regions[i].end);
    }
    /* frame 0 is withheld without being in any range list */
    if (regions[0].base == 0) P.st.reserved_pages++; /* frame 0 */
    P.ready = 1;
    return AX_PMM_OK;
}

int ax_pmm_add_region(uint64_t base, uint64_t end)
{
    if (!P.ready || ((base | end) & (AX_PMM_PAGE_SIZE - 1)) || end <= base ||
        (end >> AX_PMM_PAGE_SHIFT) > P.max_pfn)
        return AX_PMM_EINVAL;
    /* reject overlap with anything already free at order 0..max along the chain is not enough;
     * the caller guarantees no overlap with managed memory (documented). */
    if (!block_in_one_zone(base >> AX_PMM_PAGE_SHIFT, 0) || zone_of(base >> AX_PMM_PAGE_SHIFT) != zone_of((end >> AX_PMM_PAGE_SHIFT) - 1))
        return AX_PMM_EINVAL; /* must not cross a zone boundary */
    P.st.total_pages += pages_in(base, end);
    P.st.zone_total[zone_of(base >> AX_PMM_PAGE_SHIFT)] += pages_in(base, end);
    P.st.reserved_pages += reserved_in(base, end);
    range_free(base, end);
    return AX_PMM_OK;
}

static uint64_t alloc_in(unsigned order, int zone)
{
    uint64_t zlo = zone == AX_ZONE_LOW1M ? 0 : zone == AX_ZONE_DMA32 ? PFN_1M : PFN_4G;
    uint64_t zhi = zone == AX_ZONE_LOW1M ? PFN_1M : zone == AX_ZONE_DMA32 ? PFN_4G : P.max_pfn;
    if (zhi > P.max_pfn) zhi = P.max_pfn;
    for (unsigned o = order; o <= AX_PMM_ORDER_MAX; o++) {
        uint64_t lo = (zlo + (1ull << o) - 1) >> o, hi = zhi >> o;
        uint64_t i = bit_find(o, lo, hi);
        if (i == NO_BIT) continue;
        bit_clr(o, i);
        uint64_t pfn = i << o;
        while (o > order) { /* split, keep lower half */
            o--;
            bit_set(o, (pfn >> o) + 1);
        }
        P.st.free_pages[zone] -= 1ull << order;
        return pfn;
    }
    return 0;
}

uint64_t ax_page_alloc(unsigned order, uint32_t flags)
{
    if (!P.ready || order > AX_PMM_ORDER_MAX) return 0;
    uint64_t pfn = 0;
    if (flags & AX_ALLOC_LOW1M)       pfn = alloc_in(order, AX_ZONE_LOW1M);
    else if (flags & AX_ALLOC_DMA32)  pfn = alloc_in(order, AX_ZONE_DMA32);
    else {
        pfn = alloc_in(order, AX_ZONE_NORMAL);
        if (!pfn) pfn = alloc_in(order, AX_ZONE_DMA32);
    }
    if (!pfn) return 0;
    uint64_t phys = pfn << AX_PMM_PAGE_SHIFT;
    if (flags & AX_ALLOC_ZERO) {
        uint64_t *w = virt(phys);
        for (uint64_t i = 0; i < (AX_PMM_PAGE_SIZE << order) / 8; i++) w[i] = 0;
    }
    return phys;
}

void ax_page_free(uint64_t phys, unsigned order)
{
    uint64_t pfn = phys >> AX_PMM_PAGE_SHIFT;
    if (!P.ready || order > AX_PMM_ORDER_MAX || (phys & (AX_PMM_PAGE_SIZE - 1)) || pfn == 0 ||
        (pfn & ((1ull << order) - 1)) || pfn + (1ull << order) > P.max_pfn ||
        !block_in_one_zone(pfn, order)) {
        P.bad_frees++;
        return;
    }
    for (unsigned o = order; o <= AX_PMM_ORDER_MAX; o++) { /* already inside a free block? */
        if (bit_get(o, pfn >> o)) { P.bad_frees++; return; }
    }
    for (unsigned k = 0; k < order; k++) { /* free sub-blocks already inside it? (wrong-order free) */
        if (bit_find(k, pfn >> k, (pfn + (1ull << order)) >> k) != NO_BIT) { P.bad_frees++; return; }
    }
    block_free(pfn, order);
    P.st.free_pages[zone_of(pfn)] += 1ull << order;
}

void ax_pmm_get_stats(struct ax_pmm_stats *out) { *out = P.st; }
uint64_t ax_pmm_bad_frees(void) { return P.bad_frees; }

void ax_pmm_get_memmap_stats(struct ax_memmap_stats *out)
{
    out->total_pages = P.st.total_pages;
    out->reserved_pages = P.st.reserved_pages;
    for (int z = 0; z < AX_ZONE_COUNT; z++) {
        out->zone_total[z] = P.st.zone_total[z];
        out->free_pages[z] = P.st.free_pages[z];
    }
}

void *ax_phys_to_virt(uint64_t phys) { return (void *)(uintptr_t)(phys + P.hhdm); }
uint64_t ax_hhdm_virt_to_phys(const void *virt) { return (uint64_t)(uintptr_t)virt - P.hhdm; }
uint64_t ax_pmm_hhdm_offset(void) { return P.hhdm; }
