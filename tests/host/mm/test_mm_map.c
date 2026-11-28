// SPDX-License-Identifier: MIT
#include "../axtest.h"
#ifndef HAVE_MAP
int run_mm_map(void) { AXT_BEGIN("host_mm_map"); AXT_SKIP("implementation_not_available"); AXT_END(); return 0; }
#else
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <ax/pmm.h>
#include <ax/paging.h>
#include <ax/walk.h>
#include <ax/mm_cpu.h>
#include "fake_phys.h"

/* The real map.c, pmm.c, walk.c and pte.c run here over the fake arena. Only the CPU-side hooks are stubbed. */
#define EINVAL_ 22
#define ENOENT_ 2
#define ENOMEM_ 12
#define ENODEV_ 19
#define EEXIST_ 17
#define MIB (1ull << 20)
#define PG  4096ull

bool ax_mm_cpu_nx_enabled = true;
static struct ax_mm_cpu_caps caps = { .nx = true, .pat = true, .pge = true, .phys_bits = 40, .virt_bits = 48 };
const struct ax_mm_cpu_caps *ax_mm_cpu_caps(void) { return &caps; }
/* Cache bits per the table in ax/mm_cpu.h: WB none, WC PWT, UC- PCD, UC PCD|PWT, WP PAT|PWT, WT PAT|PCD|PWT. */
uint64_t ax_pte_cache_bits(enum ax_cache_type t, bool large)
{
    uint64_t pat = large ? (1ull << 12) : (1ull << 7);
    switch (t) {
    case AX_CACHE_WC: return AX_PTE_PWT;
    case AX_CACHE_UCMINUS: return AX_PTE_PCD;
    case AX_CACHE_UC: return AX_PTE_PCD | AX_PTE_PWT;
    case AX_CACHE_WP: return pat | AX_PTE_PWT;
    case AX_CACHE_WT: return pat | AX_PTE_PCD | AX_PTE_PWT;
    default: return 0;
    }
}
/* W04's standalone pmm.c does not define the HHDM helper that mm-int adds; weak so either pmm.c links. */
__attribute__((weak)) void *ax_phys_to_virt(uint64_t p) { return fake_p2v(p); }
static unsigned flushes; static uint64_t last_flush __attribute__((unused));
void ax_tlb_flush_page(uint64_t v) { flushes++; last_flush = v; }

struct ax_aspace { uint64_t root; };
static struct ax_aspace *cur_as;
struct ax_aspace *ax_aspace_current(void) { return cur_as; }
uint64_t ax_aspace_root_phys(const struct ax_aspace *as) { return as->root; }

static void *w_p2v(uint64_t p, void *c) { (void)c; return fake_p2v(p); }
static int w_alloc(uint64_t *p, void *c) { (void)c; uint64_t x = ax_page_alloc(0, 0); if (!x) return AX_WERR_NOMEM; *p = x; return 0; }
static const struct ax_walk_ops WOPS = { .phys_to_virt = w_p2v, .alloc_table = w_alloc, .ctx = 0 };

static struct ax_aspace *new_as(void)
{
    struct ax_aspace *a = malloc(sizeof *a);
    a->root = ax_page_alloc(0, AX_ALLOC_ZERO);
    return a;
}
static uint64_t free_pages(void) { struct ax_pmm_stats s; ax_pmm_get_stats(&s); return s.free_pages[0] + s.free_pages[1] + s.free_pages[2]; }
static int rawpte(struct ax_aspace *a, uint64_t v, struct ax_walk_result *r) { return ax_walk_lookup(&WOPS, a->root, v, r); }

static uint64_t lcg = 5;
static uint32_t rnd(void) { lcg = lcg * 6364136223846793005ull + 1442695040888963407ull; return (uint32_t)(lcg >> 33); }

#define UV  0x0000000000400000ull           /* user window */
#define KV  (AX_KERNEL_BASE + 0x100000ull)  /* kernel window */

int run_mm_map(void)
{
    struct ax_walk_result r; uint64_t ph; uint32_t fl;
    AXT_BEGIN("host_mm_map");
    fake_phys_fini();
    static const struct ax_region REG[] = { { 1 * MIB, 17 * MIB, AX_ZONE_DMA32 } };
    if (fake_phys_init(1ull << 30) != 0 || fake_phys_back(1 * MIB, 16 * MIB) != 0 ||
        ax_pmm_init(REG, 1, fake_hhdm_offset(), NULL, 0, 0) != AX_PMM_OK) { AXT_CHECK("environment_ready", 0); AXT_END(); return 1; }
    struct ax_aspace *as = new_as();

    /* ================= argument validation ================= */
    AXT_EQ("map_null_as", ax_map(NULL, KV, 0x1000, PG, 0), -EINVAL_);
    AXT_EQ("map_len_zero", ax_map(as, KV, 0x1000, 0, 0), -EINVAL_);
    AXT_EQ("map_virt_unaligned", ax_map(as, KV + 1, 0x1000, PG, 0), -EINVAL_);
    AXT_EQ("map_len_unaligned", ax_map(as, KV, 0x1000, PG + 1, 0), -EINVAL_);
    AXT_EQ("map_phys_unaligned", ax_map(as, KV, 0x1001, PG, 0), -EINVAL_);
    AXT_EQ("map_alloc_null_as", ax_map_alloc(NULL, KV, PG, 0), -EINVAL_);
    AXT_EQ("map_alloc_len_zero", ax_map_alloc(as, KV, 0, 0), -EINVAL_);
    AXT_EQ("protect_len_zero", ax_protect(as, KV, 0, 0), -EINVAL_);
    AXT_EQ("unmap_len_zero", ax_unmap(as, KV, 0), -EINVAL_);
    AXT_EQ("unmap_virt_unaligned", ax_unmap(as, KV + 8, PG), -EINVAL_);
    AXT_EQ("unmap_null_as", ax_unmap(NULL, KV, PG), -EINVAL_);
    AXT_EQ("wraparound_at_top", ax_map(as, 0xFFFFFFFFFFFFF000ull, 0x1000, 0x2000, 0), -EINVAL_);
    AXT_EQ("huge_len_overflow", ax_map(as, KV, 0x1000, (size_t)0xFFFFFFFFFFFFF000ull, 0), -EINVAL_);
    AXT_EQ("range_straddles_halves", ax_map(as, AX_KERNEL_BASE - PG, 0x1000, 2 * PG, 0), -EINVAL_);
    AXT_EQ("noncanonical_start_user_flag", ax_map(as, 0x0000800000000000ull, 0x1000, PG, AX_MAP_USER), -EINVAL_);
    AXT_EQ("noncanonical_middle", ax_map(as, 0x0000900000000000ull, 0x1000, PG, AX_MAP_USER), -EINVAL_);
    AXT_EQ("noncanonical_below_kernel_half", ax_map(as, 0xFFFF000000000000ull, 0x1000, PG, 0), -EINVAL_);
    AXT_EQ("user_range_into_hole", ax_map(as, 0x00007FFFFFFFE000ull, 0x1000, 3 * PG, AX_MAP_USER), -EINVAL_);
    AXT_EQ("unmap_noncanonical", ax_unmap(as, 0x0000800000000000ull, PG), -EINVAL_);
    AXT_EQ("unknown_flag_bit", ax_map(as, KV, 0x1000, PG, 1u << 20), -EINVAL_);
    AXT_EQ("wx_map", ax_map(as, KV, 0x1000, PG, AX_MAP_WRITE | AX_MAP_EXEC), -EINVAL_);
    AXT_EQ("wx_map_alloc", ax_map_alloc(as, KV, PG, AX_MAP_WRITE | AX_MAP_EXEC), -EINVAL_);
    AXT_EQ("wx_protect", ax_protect(as, KV, PG, AX_MAP_WRITE | AX_MAP_EXEC), -EINVAL_);
    AXT_EQ("wx_user", ax_map(as, UV, 0x1000, PG, AX_MAP_USER | AX_MAP_WRITE | AX_MAP_EXEC), -EINVAL_);
    AXT_EQ("uncached_and_wc", ax_map(as, KV, 0x1000, PG, AX_MAP_UNCACHED | AX_MAP_WC), -EINVAL_);
    AXT_EQ("user_and_global", ax_map(as, UV, 0x1000, PG, AX_MAP_USER | AX_MAP_GLOBAL), -EINVAL_);
    AXT_EQ("user_flag_in_kernel_half", ax_map(as, KV, 0x1000, PG, AX_MAP_USER), -EINVAL_);
    AXT_EQ("kernel_mapping_in_user_half", ax_map(as, UV, 0x1000, PG, AX_MAP_WRITE), -EINVAL_);
    AXT_EQ("user_below_min_at_zero", ax_map(as, 0, 0x1000, PG, AX_MAP_USER), -EINVAL_);
    AXT_EQ("user_just_below_min", ax_map(as, AX_USER_MIN - PG, 0x1000, PG, AX_MAP_USER), -EINVAL_);
    AXT_EQ("user_range_starting_below_min", ax_map(as, AX_USER_MIN - PG, 0x1000, 3 * PG, AX_MAP_USER), -EINVAL_);
    AXT_EQ("user_at_min_ok", ax_map(as, AX_USER_MIN, 0x1000, PG, AX_MAP_USER), 0);
    AXT_EQ("user_last_valid_page_ok", ax_map(as, AX_USER_MAX - PG, 0x2000, PG, AX_MAP_USER), 0);
    AXT_EQ("user_at_exclusive_max_rejected", ax_map(as, AX_USER_MAX, 0x3000, PG, AX_MAP_USER), -EINVAL_);
    AXT_EQ("user_range_reaching_max_rejected", ax_map(as, AX_USER_MAX - PG, 0x3000, 2 * PG, AX_MAP_USER), -EINVAL_);
    AXT_EQ("rejected_calls_mapped_nothing", ax_translate(as, KV, &ph, NULL), -ENOENT_);
    ax_unmap(as, AX_USER_MIN, PG); ax_unmap(as, AX_USER_MAX - PG, PG);

    /* ================= PTE bits (raw) ================= */
    ax_mm_cpu_nx_enabled = true; caps.nx = true;
    AXT_EQ("map_rw_nx_kernel", ax_map(as, KV, 0x5000, PG, AX_MAP_WRITE), 0);
    rawpte(as, KV, &r);
    AXT_CHECK("raw_pte_p_w_nx_phys", (r.pte & AX_PTE_P) && (r.pte & AX_PTE_W) && (r.pte & AX_PTE_NX) && !(r.pte & AX_PTE_U) && !(r.pte & AX_PTE_G) && !(r.pte & AX_PTE_OWNED) && r.page_phys == 0x5000);
    AXT_CHECK("raw_pte_cache_bits_clear_by_default", !(r.pte & (AX_PTE_PWT | AX_PTE_PCD | AX_PTE_PAT)));
    ax_unmap(as, KV, PG);
    AXT_EQ("map_exec_kernel", ax_map(as, KV, 0x5000, PG, AX_MAP_EXEC), 0);
    rawpte(as, KV, &r);
    AXT_CHECK("exec_has_no_nx_and_no_write", !(r.pte & AX_PTE_NX) && !(r.pte & AX_PTE_W));
    ax_unmap(as, KV, PG);
    AXT_EQ("map_nonexec_readonly_has_nx", ax_map(as, KV, 0x5000, PG, 0), 0);
    rawpte(as, KV, &r); AXT_CHECK("readonly_data_page_is_nx", (r.pte & AX_PTE_NX) && !(r.pte & AX_PTE_W)); ax_unmap(as, KV, PG);
    ax_map(as, KV, 0x5000, PG, AX_MAP_WRITE | AX_MAP_GLOBAL);
    rawpte(as, KV, &r); AXT_CHECK("global_bit", (r.pte & AX_PTE_G) != 0); ax_unmap(as, KV, PG);
    ax_map(as, KV, 0x5000, PG, AX_MAP_WRITE | AX_MAP_UNCACHED);
    rawpte(as, KV, &r); AXT_CHECK("uncached_is_pcd_pwt_only", (r.pte & (AX_PTE_PWT | AX_PTE_PCD | AX_PTE_PAT)) == (AX_PTE_PWT | AX_PTE_PCD)); ax_unmap(as, KV, PG);
    ax_map(as, KV, 0x5000, PG, AX_MAP_WRITE | AX_MAP_WC);
    rawpte(as, KV, &r); AXT_CHECK("wc_is_pwt_only", (r.pte & (AX_PTE_PWT | AX_PTE_PCD | AX_PTE_PAT)) == AX_PTE_PWT); ax_unmap(as, KV, PG);
    ax_map(as, UV, 0x5000, PG, AX_MAP_USER | AX_MAP_WRITE);
    rawpte(as, UV, &r); AXT_CHECK("user_bit_and_nx_on_user_data", (r.pte & AX_PTE_U) && (r.pte & AX_PTE_W) && (r.pte & AX_PTE_NX)); ax_unmap(as, UV, PG);
    ax_map(as, UV, 0x5000, PG, AX_MAP_USER | AX_MAP_EXEC);
    rawpte(as, UV, &r); AXT_CHECK("user_text_page_exec_not_writable", (r.pte & AX_PTE_U) && !(r.pte & AX_PTE_NX) && !(r.pte & AX_PTE_W)); ax_unmap(as, UV, PG);

    /* ================= NX capability states ================= */
    {
        uint64_t before = free_pages();
        ax_mm_cpu_nx_enabled = false; caps.nx = true;                 /* CPU has NX but EFER.NXE not set yet */
        AXT_EQ("nx_capable_not_enabled_map_is_enodev", ax_map(as, KV, 0x5000, PG, AX_MAP_WRITE), -ENODEV_);
        AXT_EQ("nx_capable_not_enabled_map_alloc_is_enodev", ax_map_alloc(as, KV, PG, 0), -ENODEV_);
        AXT_EQ("nx_capable_not_enabled_protect_is_enodev", ax_protect(as, KV, PG, 0), -ENODEV_);
        AXT_EQ("enodev_mapped_nothing", ax_translate(as, KV, &ph, NULL), -ENOENT_);
        AXT_EQ("enodev_allocated_nothing", free_pages(), before);
        AXT_EQ("exec_mapping_allowed_while_nx_pending", ax_map(as, KV, 0x5000, PG, AX_MAP_EXEC), 0);
        rawpte(as, KV, &r); AXT_CHECK("exec_pte_has_no_reserved_nx_bit", !(r.pte & AX_PTE_NX));
        AXT_EQ("unmap_unaffected_by_nx_state", ax_unmap(as, KV, PG), 0);
        caps.nx = false;                                              /* CPU without NX: cannot enforce, but must allow */
        AXT_EQ("cpu_without_nx_allows_nonexec_map", ax_map(as, KV, 0x5000, PG, AX_MAP_WRITE), 0);
        rawpte(as, KV, &r); AXT_CHECK("cpu_without_nx_never_sets_reserved_bit63", !(r.pte & AX_PTE_NX));
        AXT_CHECK("cpu_without_nx_translate_reports_exec", (ax_translate(as, KV, &ph, &fl) == 0) && (fl & AX_MAP_EXEC));
        ax_unmap(as, KV, PG);
        ax_mm_cpu_nx_enabled = true; caps.nx = true;
    }

    /* ================= ax_map / translate ================= */
    {
        uint64_t f0 = free_pages();
        AXT_EQ("map_5_pages", ax_map(as, KV, 0x100000, 5 * PG, AX_MAP_WRITE), 0);
        int ok = 1;
        for (int i = 0; i < 5; i++) if (ax_translate(as, KV + i * PG + 0x10, &ph, &fl) != 0 || ph != 0x100000 + i * PG + 0x10 || !(fl & AX_MAP_WRITE) || (fl & AX_MAP_EXEC)) ok = 0;
        AXT_CHECK("translate_each_page_contiguous_phys_offset_and_flags", ok);
        AXT_EQ("translate_past_end_unmapped", ax_translate(as, KV + 5 * PG, &ph, NULL), -ENOENT_);
        AXT_EQ("translate_null_phys", ax_translate(as, KV, NULL, NULL), -EINVAL_);
        AXT_EQ("translate_null_as", ax_translate(NULL, KV, &ph, NULL), -EINVAL_);
        AXT_EQ("translate_flags_null_ok", ax_translate(as, KV, &ph, NULL), 0);
        uint64_t f1 = free_pages();
        AXT_EQ("remap_same_range_eexist", ax_map(as, KV, 0x200000, 5 * PG, AX_MAP_WRITE), -EEXIST_);
        AXT_EQ("failed_remap_kept_original", (ax_translate(as, KV, &ph, NULL), ph), 0x100000);
        AXT_EQ("failed_remap_allocated_nothing", free_pages(), f1);
        AXT_EQ("unmap_5_pages_not_owned_frees_no_frames", (ax_unmap(as, KV, 5 * PG), free_pages()), f1);
        AXT_EQ("unmapped_after_unmap", ax_translate(as, KV, &ph, NULL), -ENOENT_);
        AXT_EQ("remap_after_unmap_ok", ax_map(as, KV, 0x300000, PG, 0), 0);
        ax_unmap(as, KV, PG);
        (void)f0;

        /* rollback: page 3 of 6 already mapped */
        AXT_EQ("premap_page3", ax_map(as, KV + 3 * PG, 0x700000, PG, AX_MAP_WRITE), 0);
        AXT_EQ("map_over_hole_with_one_existing_eexist", ax_map(as, KV, 0x100000, 6 * PG, AX_MAP_WRITE), -EEXIST_);
        ok = 1;
        for (int i = 0; i < 6; i++) { int rc = ax_translate(as, KV + i * PG, &ph, NULL); if (i == 3 ? (rc != 0 || ph != 0x700000) : rc != -ENOENT_) ok = 0; }
        AXT_CHECK("map_rolls_back_pages_it_added_and_keeps_existing_one", ok);
        ax_unmap(as, KV + 3 * PG, PG);

        /* rollback on phys overflow in the middle of the range */
        AXT_EQ("map_phys_beyond_52_bits_midway", ax_map(as, KV, (1ull << 52) - PG, 2 * PG, 0), -EINVAL_);
        AXT_EQ("overflow_rollback_removed_first_page", ax_translate(as, KV, &ph, NULL), -ENOENT_);

        /* a range spanning PT and PD boundaries */
        uint64_t big = AX_KERNEL_BASE + (2ull << 30) - 3 * PG;     /* crosses a 1 GiB boundary */
        AXT_EQ("map_range_across_pdpt_boundary", ax_map(as, big, 0x400000, 8 * PG, AX_MAP_WRITE), 0);
        ok = 1; for (int i = 0; i < 8; i++) if (ax_translate(as, big + i * PG, &ph, NULL) || ph != 0x400000 + i * PG) ok = 0;
        AXT_CHECK("boundary_crossing_range_all_present", ok);
        AXT_EQ("unmap_boundary_range", ax_unmap(as, big, 8 * PG), 0);
    }

    /* ================= flags round trip through translate ================= */
    {
        int ok = 1; unsigned n = 0;
        for (unsigned m = 0; m < 32; m++) {
            uint32_t f = 0;
            if (m & 1) f |= AX_MAP_WRITE;
            if (m & 2) f |= AX_MAP_EXEC;
            if (m & 4) f |= AX_MAP_UNCACHED;
            if (m & 8) f |= AX_MAP_WC;
            if (m & 16) f |= AX_MAP_GLOBAL;
            int expect_ok = !((f & AX_MAP_WRITE) && (f & AX_MAP_EXEC)) && !((f & AX_MAP_UNCACHED) && (f & AX_MAP_WC));
            int rc = ax_map(as, KV, 0x9000, PG, f);
            if (expect_ok != (rc == 0)) { ok = 0; continue; }
            if (rc) continue;
            n++;
            uint32_t got = 0; ax_translate(as, KV, &ph, &got);
            if (got != f) ok = 0;
            ax_unmap(as, KV, PG);
        }
        AXT_CHECK("kernel_flag_combinations_accepted_and_reported_exactly", ok && n == 18);
        ok = 1; n = 0;
        for (unsigned m = 0; m < 16; m++) {
            uint32_t f = AX_MAP_USER;
            if (m & 1) f |= AX_MAP_WRITE;
            if (m & 2) f |= AX_MAP_EXEC;
            if (m & 4) f |= AX_MAP_UNCACHED;
            if (m & 8) f |= AX_MAP_WC;
            int expect_ok = !((f & AX_MAP_WRITE) && (f & AX_MAP_EXEC)) && !((f & AX_MAP_UNCACHED) && (f & AX_MAP_WC));
            int rc = ax_map(as, UV, 0x9000, PG, f);
            if (expect_ok != (rc == 0)) { ok = 0; continue; }
            if (rc) continue;
            n++;
            uint32_t got = 0; ax_translate(as, UV, &ph, &got);
            if (got != f) ok = 0;
            ax_unmap(as, UV, PG);
        }
        AXT_CHECK("user_flag_combinations_accepted_and_reported_exactly", ok && n == 9);
        ax_map(as, KV, 0x9000, PG, AX_MAP_HUGE | AX_MAP_WRITE);
        ax_translate(as, KV, &ph, &fl);
        AXT_EQ("huge_hint_is_not_reported_back", fl, AX_MAP_WRITE);
        ax_unmap(as, KV, PG);
    }

    /* ================= ax_map_alloc ================= */
    {
        /* prime the page tables of both windows so later free-page deltas are exact */
        ax_map_alloc(as, KV, 64 * PG, AX_MAP_WRITE); ax_unmap(as, KV, 64 * PG);
        ax_map_alloc(as, UV, 64 * PG, AX_MAP_USER | AX_MAP_WRITE); ax_unmap(as, UV, 64 * PG);
        uint64_t base = free_pages();
        /* dirty some frames first so zeroing is observable */
        { uint64_t d[16]; for (int i = 0; i < 16; i++) { d[i] = ax_page_alloc(0, 0); memset(fake_p2v(d[i]), 0xAA, PG); } for (int i = 0; i < 16; i++) ax_page_free(d[i], 0); }
        AXT_EQ("map_alloc_16_pages", ax_map_alloc(as, KV, 16 * PG, AX_MAP_WRITE), 0);
        AXT_EQ("map_alloc_consumed_16_frames", base - free_pages(), 16);
        int ok = 1, own = 1, dist = 1;
        uint64_t seen[16];
        for (int i = 0; i < 16; i++) {
            ax_translate(as, KV + i * PG, &ph, NULL); seen[i] = ph;
            if (!fake_phys_all_equal(ph, PG, 0)) ok = 0;
            rawpte(as, KV + i * PG, &r); if (!(r.pte & AX_PTE_OWNED)) own = 0;
            for (int j = 0; j < i; j++) if (seen[j] == ph) dist = 0;
        }
        AXT_CHECK("map_alloc_frames_are_zeroed_even_if_reused_dirty", ok);
        AXT_CHECK("map_alloc_marks_pte_owned", own);
        AXT_CHECK("map_alloc_frames_distinct", dist);
        memset(fake_p2v(seen[3]), 0x77, PG);
        AXT_EQ("protect_keeps_ownership", ax_protect(as, KV, 16 * PG, 0), 0);
        rawpte(as, KV, &r); AXT_CHECK("owned_bit_survives_protect", (r.pte & AX_PTE_OWNED) != 0);
        AXT_EQ("unmap_owned_returns_frames", (ax_unmap(as, KV, 16 * PG), free_pages()), base);
        AXT_EQ("no_bad_frees_from_unmap", ax_pmm_bad_frees(), 0);
        AXT_EQ("unmap_twice_ok_and_idempotent", ax_unmap(as, KV, 16 * PG), 0);
        AXT_EQ("second_unmap_freed_nothing_more", free_pages(), base);

        /* ENOMEM rollback: leave exactly 5 frames */
        uint64_t hold[8192]; unsigned nh = 0, p;
        while (free_pages() > 5 && nh < 8192) { p = (unsigned)ax_page_alloc(0, 0); if (!p) break; hold[nh++] = p; }
        uint64_t fp = free_pages();
        AXT_EQ("only_five_frames_left", fp, 5);
        AXT_EQ("map_alloc_enomem", ax_map_alloc(as, KV, 8 * PG, AX_MAP_WRITE), -ENOMEM_);
        AXT_EQ("enomem_rolled_back_all_frames", free_pages(), 5);
        AXT_EQ("enomem_mapped_nothing", ax_translate(as, KV, &ph, NULL), -ENOENT_);
        AXT_EQ("map_alloc_exactly_five_fits", ax_map_alloc(as, KV, 5 * PG, AX_MAP_WRITE), 0);
        AXT_EQ("then_empty", free_pages(), 0);
        ax_unmap(as, KV, 5 * PG);
        for (unsigned i = 0; i < nh; i++) ax_page_free(hold[i], 0);
        AXT_EQ("memory_fully_restored", free_pages(), base);

        /* EEXIST rollback frees the frames it took */
        ax_map(as, KV + 2 * PG, 0x1000000, PG, 0);
        AXT_EQ("map_alloc_over_existing_page_eexist", ax_map_alloc(as, KV, 6 * PG, AX_MAP_WRITE), -EEXIST_);
        AXT_EQ("eexist_rollback_returned_frames", free_pages(), base);
        AXT_CHECK("eexist_rollback_left_only_the_existing_page", ax_translate(as, KV, &ph, NULL) == -ENOENT_ && ax_translate(as, KV + 2 * PG, &ph, NULL) == 0 && ph == 0x1000000 && ax_translate(as, KV + 5 * PG, &ph, NULL) == -ENOENT_);
        ax_unmap(as, KV + 2 * PG, PG);
        AXT_EQ("non_owned_page_frame_never_freed", free_pages(), base);

        /* user half */
        AXT_EQ("user_map_alloc", ax_map_alloc(as, UV, 4 * PG, AX_MAP_USER | AX_MAP_WRITE), 0);
        rawpte(as, UV, &r); AXT_CHECK("user_alloc_pte_has_u_w_nx_owned", (r.pte & AX_PTE_U) && (r.pte & AX_PTE_W) && (r.pte & AX_PTE_NX) && (r.pte & AX_PTE_OWNED));
        AXT_EQ("user_unmap_frees_frames", (ax_unmap(as, UV, 4 * PG), free_pages()), base);
    }

    /* ================= ax_unmap ================= */
    {
        ax_map(as, KV, 0x100000, 2 * PG, 0); ax_map(as, KV + 4 * PG, 0x200000, 2 * PG, 0);
        AXT_EQ("unmap_range_with_holes_ok", ax_unmap(as, KV, 8 * PG), 0);
        AXT_CHECK("all_gone", ax_translate(as, KV, &ph, NULL) == -ENOENT_ && ax_translate(as, KV + 4 * PG, &ph, NULL) == -ENOENT_);
        AXT_EQ("unmap_never_mapped_range_ok", ax_unmap(as, KV + 0x10000000ull, 8 * PG), 0);
    }

    /* ================= ax_protect ================= */
    {
        ax_map(as, KV, 0x100000, 4 * PG, AX_MAP_WRITE);
        AXT_EQ("protect_to_readonly", ax_protect(as, KV, 4 * PG, 0), 0);
        int ok = 1; for (int i = 0; i < 4; i++) { ax_translate(as, KV + i * PG, &ph, &fl); if (fl & AX_MAP_WRITE || ph != 0x100000 + i * PG) ok = 0; }
        AXT_CHECK("protect_changed_flags_kept_frames", ok);
        AXT_EQ("protect_to_exec", ax_protect(as, KV, 4 * PG, AX_MAP_EXEC), 0);
        rawpte(as, KV, &r); AXT_CHECK("exec_protect_cleared_nx", !(r.pte & AX_PTE_NX));
        AXT_EQ("protect_back_to_data_sets_nx_again", (ax_protect(as, KV, 4 * PG, AX_MAP_WRITE), rawpte(as, KV, &r), (r.pte & AX_PTE_NX) != 0), 1);
        AXT_EQ("protect_to_uncached", ax_protect(as, KV, PG, AX_MAP_WRITE | AX_MAP_UNCACHED), 0);
        rawpte(as, KV, &r); AXT_CHECK("protect_set_cache_bits", (r.pte & (AX_PTE_PWT | AX_PTE_PCD)) == (AX_PTE_PWT | AX_PTE_PCD));
        AXT_EQ("protect_uncached_to_wc", ax_protect(as, KV, PG, AX_MAP_WRITE | AX_MAP_WC), 0);
        rawpte(as, KV, &r); AXT_CHECK("uc_to_wc_clears_pcd", (r.pte & (AX_PTE_PWT | AX_PTE_PCD)) == AX_PTE_PWT);
        AXT_EQ("protect_back_to_wb", ax_protect(as, KV, PG, AX_MAP_WRITE), 0);
        rawpte(as, KV, &r); AXT_CHECK("wc_to_wb_clears_all_cache_bits", !(r.pte & (AX_PTE_PWT | AX_PTE_PCD | AX_PTE_PAT)));
        AXT_EQ("protect_global_on_and_off", (ax_protect(as, KV, PG, AX_MAP_WRITE | AX_MAP_GLOBAL), rawpte(as, KV, &r), (r.pte & AX_PTE_G) != 0), 1);
        ax_protect(as, KV, PG, AX_MAP_WRITE);
        rawpte(as, KV, &r); AXT_CHECK("global_cleared_by_protect", !(r.pte & AX_PTE_G));

        /* all-or-nothing: a hole in the range */
        ax_unmap(as, KV + 2 * PG, PG);
        ax_protect(as, KV, 4 * PG, 0);                              /* ignored: hole -> ENOENT */
        AXT_EQ("protect_with_hole_enoent", ax_protect(as, KV, 4 * PG, AX_MAP_EXEC), -ENOENT_);
        ok = 1; for (int i = 0; i < 4; i++) { if (i == 2) continue; rawpte(as, KV + i * PG, &r); if (!(r.pte & AX_PTE_NX)) ok = 0; }
        AXT_CHECK("failed_protect_changed_no_page", ok);
        AXT_EQ("protect_unmapped_range_enoent", ax_protect(as, KV + 0x20000000ull, PG, 0), -ENOENT_);
        AXT_EQ("protect_user_flag_in_kernel_half", ax_protect(as, KV, PG, AX_MAP_USER), -EINVAL_);
        ax_unmap(as, KV, 4 * PG);

        /* accessed/dirty bits survive a protect */
        ax_walk_map(&WOPS, as->root, KV, 0x300000, AX_PTE_W | AX_PTE_A | AX_PTE_D | AX_PTE_NX, 1, 0);
        AXT_EQ("protect_on_page_with_ad_bits", ax_protect(as, KV, PG, 0), 0);
        rawpte(as, KV, &r); AXT_CHECK("accessed_and_dirty_preserved", (r.pte & AX_PTE_A) && (r.pte & AX_PTE_D) && !(r.pte & AX_PTE_W) && r.page_phys == 0x300000);
        ax_unmap(as, KV, PG);
    }

    /* ================= huge leaves (contract) ================= */
    {
        uint64_t hv = AX_KERNEL_BASE + (4ull << 30), hp = 0x40000000ull;
        AXT_EQ("install_2m_leaf_via_walker", ax_walk_map(&WOPS, as->root, hv, hp, AX_PTE_W | AX_PTE_NX | AX_PTE_G, 2, 0), 0);
        AXT_CHECK("translate_inside_2m_gives_exact_phys", ax_translate(as, hv + 0x123456, &ph, &fl) == 0 && ph == hp + 0x123456 && (fl & AX_MAP_WRITE) && !(fl & AX_MAP_EXEC) && (fl & AX_MAP_GLOBAL));
        AXT_EQ("translate_last_byte_of_2m", (ax_translate(as, hv + 0x1FFFFF, &ph, NULL), ph), hp + 0x1FFFFF);
        uint64_t f = free_pages();
        AXT_EQ("unmap_slice_of_huge_is_einval", ax_unmap(as, hv + 5 * PG, PG), -EINVAL_);
        AXT_CHECK("huge_leaf_intact_after_failed_unmap", (rawpte(as, hv, &r), r.level == 2 && r.page_phys == hp));
        AXT_EQ("protect_over_huge_is_einval", ax_protect(as, hv, PG, 0), -EINVAL_);
        AXT_EQ("map_4k_into_huge_is_eexist", ax_map(as, hv + PG, 0x5000, PG, 0), -EEXIST_);
        AXT_EQ("map_alloc_into_huge_is_eexist", ax_map_alloc(as, hv + PG, PG, 0), -EEXIST_);
        AXT_EQ("map_alloc_into_huge_returned_its_frame", free_pages(), f);
        AXT_EQ("huge_still_a_2m_leaf", (rawpte(as, hv, &r), r.level), 2);
        ax_walk_unmap(&WOPS, as->root, hv, 2, 0, NULL);
        /* HUGE hint on an aligned 2 MiB range must still produce a correct, fully translatable mapping */
        uint64_t uv = 0x40000000ull;
        AXT_EQ("huge_hint_on_aligned_2m_range", ax_map(as, uv, 0x1000000ull, 512 * PG, AX_MAP_USER | AX_MAP_WRITE | AX_MAP_HUGE), 0);
        int ok = 1;
        for (int i = 0; i < 512; i += 37) if (ax_translate(as, uv + i * PG + 8, &ph, NULL) || ph != 0x1000000ull + i * PG + 8) ok = 0;
        AXT_CHECK("huge_hint_mapping_translates_every_sampled_page_exactly", ok);
        ax_unmap(as, uv, 512 * PG);
    }

    /* ================= TLB flush policy ================= */
    {
        struct ax_aspace *other = new_as();
        cur_as = other; flushes = 0;
        ax_map(as, UV, 0x5000, 4 * PG, AX_MAP_USER | AX_MAP_WRITE);
        AXT_EQ("no_flush_for_user_pages_of_a_non_current_space", flushes, 0);
        ax_protect(as, UV, 4 * PG, AX_MAP_USER); ax_unmap(as, UV, 4 * PG);
        AXT_EQ("no_flush_for_protect_and_unmap_either", flushes, 0);
        ax_map(as, KV, 0x5000, 4 * PG, AX_MAP_WRITE);
        AXT_EQ("kernel_half_always_flushes_every_page", flushes, 4);
        ax_unmap(as, KV, 4 * PG);
        cur_as = as; flushes = 0;
        ax_map(as, UV, 0x5000, 4 * PG, AX_MAP_USER);
        AXT_EQ("current_space_flushes_every_user_page", flushes, 4);
        flushes = 0; ax_unmap(as, UV, 4 * PG);
        AXT_EQ("current_space_unmap_flushes_every_page", flushes, 4);
        flushes = 0; ax_unmap(as, UV, 4 * PG);
        AXT_EQ("unmapping_nothing_flushes_nothing", flushes, 0);
        cur_as = NULL;
        free(other);
    }

    /* ================= randomised model (user window, 64 pages) ================= */
    {
        enum { N = 64, OPS_N = 20000 };
        static struct { int mapped, owned; uint64_t phys; uint32_t flags; } m[N];
        ax_map_alloc(as, UV, N * PG, AX_MAP_USER | AX_MAP_WRITE); ax_unmap(as, UV, N * PG);   /* prime tables */
        uint64_t base = free_pages(); int bad = 0;
        for (int i = 0; i < OPS_N && bad < 5; i++) {
            unsigned a = rnd() % N, len = 1 + rnd() % 4; if (a + len > N) len = N - a;
            uint64_t v = UV + a * (uint64_t)PG;
            uint32_t f = AX_MAP_USER | ((rnd() & 1) ? AX_MAP_WRITE : (rnd() & 1) ? AX_MAP_EXEC : 0);
            switch (rnd() % 5) {
            case 0: {   /* ax_map */
                uint64_t phys = (uint64_t)(rnd() % 4096 + 1) * PG; int any = 0;
                for (unsigned k = 0; k < len; k++) any |= m[a + k].mapped;
                int rc = ax_map(as, v, phys, len * PG, f);
                if (any ? rc != -EEXIST_ : rc != 0) { bad++; break; }
                if (!any) for (unsigned k = 0; k < len; k++) { m[a + k].mapped = 1; m[a + k].owned = 0; m[a + k].phys = phys + k * PG; m[a + k].flags = f; }
                break; }
            case 1: {   /* ax_map_alloc */
                int any = 0; for (unsigned k = 0; k < len; k++) any |= m[a + k].mapped;
                int rc = ax_map_alloc(as, v, len * PG, f);
                if (any ? rc != -EEXIST_ : rc != 0) { bad++; break; }
                if (!any) for (unsigned k = 0; k < len; k++) { m[a + k].mapped = 1; m[a + k].owned = 1; ax_translate(as, v + k * PG, &m[a + k].phys, NULL); m[a + k].flags = f; }
                break; }
            case 2: {   /* ax_unmap */
                if (ax_unmap(as, v, len * PG) != 0) { bad++; break; }
                for (unsigned k = 0; k < len; k++) m[a + k].mapped = 0;
                break; }
            case 3: {   /* ax_protect */
                int all = 1; for (unsigned k = 0; k < len; k++) all &= m[a + k].mapped;
                int rc = ax_protect(as, v, len * PG, f);
                if (all ? rc != 0 : rc != -ENOENT_) { bad++; break; }
                if (all) for (unsigned k = 0; k < len; k++) m[a + k].flags = f;
                break; }
            default: {  /* ax_translate */
                int rc = ax_translate(as, v + (rnd() & 0xFFF), &ph, &fl);
                if (m[a].mapped ? (rc != 0 || (ph & ~0xFFFull) != m[a].phys || fl != m[a].flags) : rc != -ENOENT_) bad++;
                break; }
            }
        }
        AXT_EQ("random_ops_match_model", bad, 0);
        for (unsigned k = 0; k < N; k++) if (m[k].mapped) ax_unmap(as, UV + k * (uint64_t)PG, PG);
        AXT_EQ("random_every_owned_frame_returned_exactly_once", free_pages(), base);
        AXT_EQ("random_no_bad_frees", ax_pmm_bad_frees(), 0);
    }
    free(as);
    fake_phys_fini();
    AXT_END();
    return axt.fail ? 1 : 0;
}
#endif
