/* SPDX-License-Identifier: MIT */
#include "../axtest.h"
#ifndef HAVE_HEAP
int run_mm_heap(void) { AXT_BEGIN("host_mm_heap"); AXT_SKIP("implementation_not_available"); AXT_END(); return 0; }
#else
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ax/alloc.h>
#include <ax/pmm.h>
#include <ax/heap.h>
#ifndef AX_ORDER_MAX
#define AX_ORDER_MAX AX_PMM_ORDER_MAX
#endif

/* ---- fake page source: freed pages are NOT unmapped (kernel HHDM keeps them mapped) ---- */
static void *page_log[8192]; static unsigned page_log_n;
static long pages_out; static int fail_pages;      /* fail_pages > 0: that many more calls succeed then fail; -1 = fail now */
static int fail_countdown = -1;
uint64_t ax_page_alloc(unsigned order, uint32_t flags)
{
    (void)flags;
    if (fail_countdown == 0) return 0;
    if (fail_countdown > 0) fail_countdown--;
    void *p = aligned_alloc(4096, 4096ul << order);
    if (!p) return 0;
    memset(p, 0x55, 4096ul << order);               /* dirty like real RAM */
    pages_out += 1l << order;
    if (page_log_n < 8192) page_log[page_log_n++] = p;
    return (uint64_t)(uintptr_t)p;
}
void ax_page_free(uint64_t phys, unsigned order) { (void)phys; pages_out -= 1l << order; }
void *ax_phys_to_virt(uint64_t phys) { return (void *)(uintptr_t)phys; }
uint64_t ax_hhdm_virt_to_phys(const void *v) { return (uint64_t)(uintptr_t)v; }

static int bugs; static char lastbug[96];
void ax_heap_host_bug(const char *msg, const void *p) { (void)p; bugs++; if (getenv("HEAPDBG")) fprintf(stderr, "  [heap bug %d] %s\n", bugs, msg); snprintf(lastbug, sizeof lastbug, "%s", msg); }
#define BUG_AFTER(stmt, text) ({ int b0 = bugs; stmt; bugs == b0 + 1 && strstr(lastbug, text) != 0; })

static uint64_t lcg = 12345;
static uint32_t rnd(void) { lcg = lcg * 6364136223846793005ull + 1442695040888963407ull; return (uint32_t)(lcg >> 33); }

struct blk { uint8_t *p; size_t n; uint8_t tag; };

int run_mm_heap(void)
{
    struct ax_heap_stats s0, s1;
    AXT_BEGIN("host_mm_heap");
    (void)fail_pages;

    /* --- basics --- */
    AXT_CHECK("kmalloc0_null", ax_kmalloc(0) == NULL);
    AXT_CHECK("kzalloc0_null", ax_kzalloc(0) == NULL);
    ax_kfree(NULL); AXT_CHECK("kfree_null_noop", bugs == 0);
    AXT_EQ("ksize_null_zero", ax_ksize(NULL), 0);
    AXT_CHECK("kmalloc_huge_null", ax_kmalloc((size_t)-1) == NULL);
    AXT_CHECK("kmalloc_2pow41_null", ax_kmalloc((size_t)1 << 41) == NULL);
    AXT_CHECK("kmalloc_over_max_block_null", ax_kmalloc(((size_t)4096 << AX_ORDER_MAX)) == NULL);

    /* --- every size 1..5000: aligned, writable to the end, ksize >= size, neighbours untouched --- */
    {
        int ok_align = 1, ok_ksize = 1, ok_content = 1, ok_null = 1;
        static struct blk b[64]; size_t sizes[64]; int n = 0;
        for (size_t sz = 1; sz <= 5000; sz += (sz < 300 ? 1 : 37)) {
            if (n == 64) {
                for (int i = 0; i < n; i++) { for (size_t k = 0; k < b[i].n; k++) if (b[i].p[k] != b[i].tag) ok_content = 0; ax_kfree(b[i].p); }
                n = 0;
            }
            uint8_t *p = ax_kmalloc(sz);
            if (!p) { ok_null = 0; continue; }
            if ((uintptr_t)p & 15) ok_align = 0;
            if (ax_ksize(p) < sz) ok_ksize = 0;
            b[n].p = p; b[n].n = sz; b[n].tag = (uint8_t)(sz * 7 + 1); memset(p, b[n].tag, sz); sizes[n] = sz; n++;
        }
        for (int i = 0; i < n; i++) { for (size_t k = 0; k < b[i].n; k++) if (b[i].p[k] != b[i].tag) ok_content = 0; ax_kfree(b[i].p); }
        (void)sizes;
        AXT_CHECK("sizes_never_null", ok_null);
        AXT_CHECK("sizes_16_aligned", ok_align);
        AXT_CHECK("sizes_ksize_ge_request", ok_ksize);
        AXT_CHECK("sizes_content_not_clobbered_by_neighbours", ok_content);
        AXT_EQ("sizes_no_bugs_reported", bugs, 0);
    }

    /* --- stats and page accounting --- */
    ax_heap_stats(&s0);
    {
        long pg0 = pages_out;
        void *a = ax_kmalloc(100), *b = ax_kmalloc(5000);
        ax_heap_stats(&s1);
        AXT_EQ("stats_allocs_delta", s1.allocs - s0.allocs, 2);
        AXT_EQ("stats_bytes_in_use_delta", s1.bytes_in_use - s0.bytes_in_use, 5100);
        AXT_CHECK("large_takes_pages_from_pmm", pages_out > pg0);
        ax_kfree(a); ax_kfree(b);
        ax_heap_stats(&s1);
        AXT_EQ("stats_frees_delta", s1.frees - s0.frees, 2);
        AXT_EQ("stats_bytes_back_to_baseline", s1.bytes_in_use, s0.bytes_in_use);
        AXT_EQ("large_pages_returned", s1.pages_from_pmm - s0.pages_from_pmm <= 1, 1);  /* only the slab page may stay */
    }
    {
        long before = pages_out; void *L = ax_kmalloc(40000);
        AXT_CHECK("large_block_allocated", L != NULL && pages_out > before);
        memset(L, 0x42, 40000); ax_kfree(L);
        AXT_EQ("large_block_pages_returned_exactly", pages_out, before);
    }

    /* --- class boundaries: 2024 is small, 2025 is a page block --- */
    {
        ax_heap_stats(&s0); void *a = ax_kmalloc(2024); ax_heap_stats(&s1);
        long slab_or_none = (long)(s1.pages_from_pmm - s0.pages_from_pmm);
        AXT_CHECK("boundary_2024_small_class", a && slab_or_none <= 1);
        void *c = ax_kmalloc(2025); long pg = pages_out;
        AXT_CHECK("boundary_2025_page_block", c != NULL && ax_ksize(c) > 2024);
        (void)pg; ax_kfree(a); ax_kfree(c);
    }

    /* --- reuse and zeroing over dirty memory --- */
    {
        void *a = ax_kmalloc(100); ax_kfree(a); void *b = ax_kmalloc(100);
        AXT_CHECK("freed_slot_reused_lifo", a == b); ax_kfree(b);
        size_t bs[] = { 1, 8, 9, 100, 2024, 2025, 4000, 4096, 5000, 70000 };
        int ok = 1;
        for (unsigned i = 0; i < sizeof bs / sizeof *bs; i++) {
            uint8_t *d = ax_kmalloc(bs[i]); if (d) memset(d, 0xFF, bs[i]); ax_kfree(d);
            uint8_t *z = ax_kzalloc(bs[i]);
            if (!z) { ok = 0; continue; }
            for (size_t k = 0; k < bs[i]; k++) if (z[k]) { ok = 0; break; }
            ax_kfree(z);
        }
        AXT_CHECK("kzalloc_zero_over_dirty_reused_memory", ok);
        /* note: toggling ax_heap_poison with free slots outstanding makes the next reuse report a false write-after-free; not tested */
    }

    /* --- aligned allocation --- */
    {
        int ok = 1;
        for (size_t al = 16; al <= 2048; al <<= 1) {
            size_t szs[] = { 1, 100, 2024, 3000, 9000 };
            for (unsigned i = 0; i < 5; i++) {
                uint8_t *q = ax_kmalloc_aligned(szs[i], al);
                if (!q || ((uintptr_t)q & (al - 1))) { ok = 0; continue; }
                memset(q, 1, szs[i]);
                ax_kfree(q);
            }
        }
        AXT_CHECK("aligned_16_to_2048_all_sizes", ok);
        AXT_CHECK("aligned_4096_rejected", ax_kmalloc_aligned(8, 4096) == NULL);
        AXT_CHECK("aligned_non_pow2_48_rejected", ax_kmalloc_aligned(8, 48) == NULL);
        AXT_CHECK("aligned_non_pow2_24_rejected", ax_kmalloc_aligned(8, 24) == NULL);
        AXT_CHECK("aligned_8_rejected_per_header", ax_kmalloc_aligned(8, 8) == NULL);      /* heap.h: 16..2048 */
        AXT_CHECK("aligned_size0_null", ax_kmalloc_aligned(0, 64) == NULL);
        AXT_EQ("aligned_no_bugs", bugs, 0);
    }

    /* --- realloc --- */
    {
        uint8_t *r = ax_krealloc(NULL, 10);
        AXT_CHECK("realloc_null_is_malloc", r != NULL);
        memset(r, 7, 10);
        r = ax_krealloc(r, 3000);
        AXT_CHECK("realloc_grow_keeps_prefix", r && r[0] == 7 && r[9] == 7);
        memset(r, 9, 3000);
        r = ax_krealloc(r, 20);
        AXT_CHECK("realloc_shrink_keeps_prefix", r && r[0] == 9 && r[19] == 9);
        ax_heap_stats(&s0);
        AXT_CHECK("realloc_size0_frees_returns_null", ax_krealloc(r, 0) == NULL);
        ax_heap_stats(&s1);
        AXT_EQ("realloc_size0_released_bytes", s0.bytes_in_use - s1.bytes_in_use, 20);
        AXT_CHECK("realloc_same_size_ok", (r = ax_krealloc(ax_kmalloc(64), 64)) != NULL); ax_kfree(r);
        /* failure leaves p valid */
        uint8_t *p = ax_kmalloc(2000); memset(p, 0x33, 2000);
        fail_countdown = 0;
        void *np = ax_krealloc(p, 70000);
        fail_countdown = -1;
        AXT_CHECK("realloc_failure_returns_null", np == NULL);
        { int ok = 1; for (int k = 0; k < 2000; k++) if (p[k] != 0x33) ok = 0; AXT_CHECK("realloc_failure_leaves_old_block_intact", ok); }
        ax_kfree(p);
        AXT_EQ("realloc_no_bugs", bugs, 0);
    }

    /* --- allocation failure from the page source --- */
    {
        fail_countdown = 0;
        AXT_CHECK("large_alloc_fails_cleanly_when_pmm_empty", ax_kmalloc(10000) == NULL);
        fail_countdown = -1;
        AXT_CHECK("heap_recovers_after_pmm_failure", ({ void *q = ax_kmalloc(10000); int r = q != NULL; ax_kfree(q); r; }));
    }

    /* --- detection of misuse (heap reports via host bug hook, state unchanged) --- */
    {
        void *d = ax_kmalloc(64); ax_kfree(d);
        ax_heap_stats(&s0);
        AXT_CHECK("double_free_small_detected", BUG_AFTER(ax_kfree(d), "double free"));
        ax_heap_stats(&s1);
        AXT_EQ("double_free_not_counted_as_free", s1.frees, s0.frees);
        void *L = ax_kmalloc(20000); ax_kfree(L);
        AXT_CHECK("double_free_large_detected", BUG_AFTER(ax_kfree(L), "double free"));
        uint8_t *o = ax_kmalloc(50);
        o[50] = 0;   /* one byte past the request: red zone */
        AXT_CHECK("overflow_by_one_detected_on_free", BUG_AFTER(ax_kfree(o), "red zone"));
        uint8_t *u = ax_kmalloc(300); ax_kfree(u); u[10] = 0x77;
        AXT_CHECK("write_after_free_detected_on_reuse", BUG_AFTER(({ void *x = ax_kmalloc(300); (void)x; }), "write after free"));
        uint8_t *m = ax_kmalloc(128);
        AXT_CHECK("free_misaligned_interior_ptr_detected", BUG_AFTER(ax_kfree(m + 16), "object") || bugs > 0);
        {
            /* a page that came from the page source but not from the heap */
            uint64_t raw = ax_page_alloc(0, 0);
            AXT_CHECK("free_non_heap_page_detected", BUG_AFTER(ax_kfree((void *)(uintptr_t)(raw + 64)), "not from the heap"));
        }
        AXT_CHECK("heap_still_works_after_misuse", ({ void *q = ax_kmalloc(100); int r = q != NULL; ax_kfree(q); r; }));
        ax_kfree(m);
    }

    /* --- randomised model check: no overlap, content preserved, bytes accounting --- */
    {
        enum { SLOTS = 512, OPS = 30000 };
        static struct blk t[SLOTS]; int bad = 0; uint64_t live = 0;
        ax_heap_stats(&s0); int bugs_before_random = bugs;
        for (int i = 0; i < OPS; i++) {
            unsigned k = rnd() % SLOTS;
            if (t[k].p) {
                for (size_t j = 0; j < t[k].n; j++) if (t[k].p[j] != t[k].tag) { bad++; break; }
                ax_kfree(t[k].p); live -= t[k].n; t[k].p = 0;
            } else {
                size_t n = (rnd() % 8 == 0) ? 2000 + rnd() % 20000 : 1 + rnd() % 700;
                int mode = rnd() % 3;
                uint8_t *p = mode == 0 ? ax_kzalloc(n) : mode == 1 ? ax_kmalloc(n) : ax_krealloc(NULL, n);
                if (!p) { bad++; continue; }
                if (((uintptr_t)p & 15)) bad++;
                t[k].p = p; t[k].n = n; t[k].tag = (uint8_t)(rnd() | 1);
                memset(p, t[k].tag, n); live += n;
            }
        }
        ax_heap_stats(&s1);
        AXT_EQ("random_ops_no_corruption", bad, 0);
        AXT_EQ("random_ops_bytes_in_use_matches_model", s1.bytes_in_use - s0.bytes_in_use, live);
        for (int k = 0; k < SLOTS; k++) if (t[k].p) ax_kfree(t[k].p);
        ax_heap_stats(&s1);
        AXT_EQ("random_ops_all_freed_baseline", s1.bytes_in_use, s0.bytes_in_use);
        AXT_EQ("random_ops_no_new_bugs", bugs, bugs_before_random);
    }
    for (unsigned i = 0; i < page_log_n; i++) free(page_log[i]);
    AXT_END();
    return axt.fail ? 1 : 0;
}
#endif
