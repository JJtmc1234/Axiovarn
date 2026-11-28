/* SPDX-License-Identifier: MIT */
#include "../axtest.h"
#ifndef HAVE_WALK
int run_mm_walk(void) { AXT_BEGIN("host_mm_walk"); AXT_SKIP("implementation_not_available"); AXT_END(); return 0; }
#else
#include <stdlib.h>
#include <string.h>
#include <ax/walk.h>
#include "fake_phys.h"
#include "fake_ptalloc.h"

#define MIB (1ull << 20)
#define GIB (1ull << 30)
#define POOL_BASE (256 * MIB)
#define POOL_PAGES 1024

static void *ops_p2v(uint64_t phys, void *ctx) { (void)ctx; return fake_p2v(phys); }
static int ops_alloc(uint64_t *phys, void *ctx) { (void)ctx; uint64_t p = fake_pt_alloc(); if (!p) return AX_WERR_NOMEM; *phys = p; return 0; }
__attribute__((unused)) static void free_fn(uint64_t phys, void *ctx) { (void)ctx; fake_pt_free(phys); }
static const struct ax_walk_ops OPS = { .phys_to_virt = ops_p2v, .alloc_table = ops_alloc, .ctx = 0 };

static uint64_t root;
static void fresh(void)
{
    fake_ptalloc_fini(); fake_ptalloc_init(POOL_BASE, POOL_PAGES);
    root = fake_pt_alloc();
}
static int M(uint64_t v, uint64_t p, uint64_t f, int l, unsigned o) { return ax_walk_map(&OPS, root, v, p, f, l, o); }
static int L(uint64_t v, struct ax_walk_result *r) { return ax_walk_lookup(&OPS, root, v, r); }
static int U(uint64_t v, int l, unsigned o, uint64_t *old) { return ax_walk_unmap(&OPS, root, v, l, o, old); }
static int P(uint64_t v, int l, uint64_t set, uint64_t clr, unsigned o) { return ax_walk_protect(&OPS, root, v, l, set, clr, o); }
static uint64_t tables(void) { return fake_pt_live() - 1; }    /* minus the root */

static uint64_t lcg = 7;
static uint32_t rnd(void) { lcg = lcg * 6364136223846793005ull + 1442695040888963407ull; return (uint32_t)(lcg >> 33); }

static const uint64_t FLAG_BITS[] = { AX_PTE_P, AX_PTE_W, AX_PTE_U, AX_PTE_PWT, AX_PTE_PCD, AX_PTE_A, AX_PTE_D, AX_PTE_PAT, AX_PTE_G, AX_PTE_OWNED, AX_PTE_NX };
#define NFB (sizeof FLAG_BITS / sizeof FLAG_BITS[0])
static uint64_t combo(unsigned m) { uint64_t f = 0; for (unsigned i = 0; i < NFB; i++) if (m & (1u << i)) f |= FLAG_BITS[i]; return f; }

int run_mm_walk(void)
{
    struct ax_walk_result r;
    AXT_BEGIN("host_mm_walk");
    fake_phys_fini();
    if (fake_phys_init(4 * GIB) != 0 || fake_phys_back(POOL_BASE, POOL_PAGES * 4096ull) != 0) { AXT_CHECK("fake_arena_ready", 0); AXT_END(); return 1; }

    /* ================= PTE encoding ================= */
    AXT_EQ("size_4k", ax_pte_size(1), 0x1000);
    AXT_EQ("size_2m", ax_pte_size(2), 0x200000);
    AXT_EQ("size_1g", ax_pte_size(3), 0x40000000);
    AXT_CHECK("size_other_levels_zero", ax_pte_size(0) == 0 && ax_pte_size(4) == 0 && ax_pte_size(-1) == 0);
    AXT_EQ("mask_4k", ax_pte_phys_mask(1), 0x000FFFFFFFFFF000ull);
    AXT_EQ("mask_2m", ax_pte_phys_mask(2), 0x000FFFFFFFE00000ull);
    AXT_EQ("mask_1g", ax_pte_phys_mask(3), 0x000FFFFFC0000000ull);
    AXT_EQ("mask_other_zero", ax_pte_phys_mask(0) | ax_pte_phys_mask(4), 0);
    {
        int ok = 1;
        for (int lv = 1; lv <= 3; lv++) {
            uint64_t phys = 0x0000123456000000ull | (lv == 1 ? 0x7000 : 0);
            phys &= ax_pte_phys_mask(lv);
            for (unsigned m = 0; m < (1u << NFB); m++) {
                uint64_t f = combo(m), pte = ax_pte_make(phys, f, lv);
                if (ax_pte_get_flags(pte, lv) != f) { ok = 0; break; }
                if (ax_pte_get_phys(pte, lv) != phys) { ok = 0; break; }
                if (lv > 1 && !(pte & AX_PTE_PS)) { ok = 0; break; }
                if (lv == 1 && (f & AX_PTE_PAT) != (pte & AX_PTE_PAT)) { ok = 0; break; }
            }
            AXT_CHECK(lv == 1 ? "roundtrip_all_2048_flag_combos_4k" : lv == 2 ? "roundtrip_all_2048_flag_combos_2m" : "roundtrip_all_2048_flag_combos_1g", ok);
            ok = 1;
        }
    }
    {
        uint64_t pte2 = ax_pte_make(0x40200000ull, AX_PTE_P | AX_PTE_PAT, 2);
        AXT_CHECK("huge_pat_lives_in_bit12_not_bit7", (pte2 & AX_PTE_PAT_HUGE) && (pte2 & AX_PTE_PS) && ax_pte_get_phys(pte2, 2) == 0x40200000ull);
        uint64_t pte2n = ax_pte_make(0x40200000ull, AX_PTE_P, 2);
        AXT_CHECK("huge_without_pat_has_bit12_clear", !(pte2n & AX_PTE_PAT_HUGE) && (pte2n & AX_PTE_PS));
        AXT_CHECK("4k_pat_stays_bit7_no_ps_semantics", (ax_pte_make(0x4000, AX_PTE_PAT, 1) & AX_PTE_PAT) != 0 && !(ax_pte_make(0x4000, AX_PTE_PAT, 1) & AX_PTE_PAT_HUGE));
        AXT_EQ("make_drops_misaligned_2m_low_bits", ax_pte_get_phys(ax_pte_make(0x40200000ull | 0x1FF000, 0, 2), 2), 0x40200000ull);
        AXT_EQ("make_drops_misaligned_1g_low_bits", ax_pte_get_phys(ax_pte_make(0x80000000ull | 0x3FFFF000, 0, 3), 3), 0x80000000ull);
        AXT_EQ("make_drops_phys_bits_above_51", ax_pte_get_phys(ax_pte_make((1ull << 52) | 0x1000, 0, 1), 1), 0x1000);
        AXT_EQ("make_ignores_unknown_flag_bits", ax_pte_make(0x1000, (1ull << 10) | (1ull << 11) | (1ull << 52), 1), 0x1000);
        AXT_EQ("nx_is_bit_63", AX_PTE_NX, 1ull << 63);
        AXT_EQ("make_does_not_add_present", ax_pte_make(0x1000, AX_PTE_W, 1) & AX_PTE_P, 0);
        uint64_t t = ax_pte_make_table(0x7000, 0), tu = ax_pte_make_table(0x7000, 1);
        AXT_EQ("table_is_p_w", t, 0x7000 | AX_PTE_P | AX_PTE_W);
        AXT_EQ("table_user_adds_u", tu, 0x7000 | AX_PTE_P | AX_PTE_W | AX_PTE_U);
        AXT_CHECK("table_has_no_nx", !(t & AX_PTE_NX) && !(tu & AX_PTE_NX));
        AXT_EQ("table_phys_roundtrip_level0", ax_pte_get_phys(tu, 0), 0x7000);
        AXT_EQ("table_masks_garbage_low_bits", ax_pte_get_phys(ax_pte_make_table(0x7FFF, 0), 0), 0x7000);
        AXT_CHECK("is_present", ax_pte_is_present(1) && !ax_pte_is_present(0) && !ax_pte_is_present(~1ull));
        AXT_CHECK("is_huge_only_levels_2_3_with_ps_and_p", ax_pte_is_huge(AX_PTE_P | AX_PTE_PS, 2) && ax_pte_is_huge(AX_PTE_P | AX_PTE_PS, 3)
                  && !ax_pte_is_huge(AX_PTE_P | AX_PTE_PS, 1) && !ax_pte_is_huge(AX_PTE_P | AX_PTE_PS, 4)
                  && !ax_pte_is_huge(AX_PTE_PS, 2) && !ax_pte_is_huge(AX_PTE_P, 2));
    }

    /* ================= lookup / map basics ================= */
    fresh();
    AXT_EQ("lookup_empty_noent", L(0x1000, &r), AX_WERR_NOENT);
    AXT_EQ("lookup_noncanonical_inval", L(0x0000800000000000ull, &r), AX_WERR_INVAL);
    AXT_EQ("lookup_noncanonical_high_inval", L(0x00FF000000000000ull, &r), AX_WERR_INVAL);
    AXT_EQ("lookup_null_out_ok_when_unmapped", L(0x2000, NULL), AX_WERR_NOENT);
    {
        uint64_t before = tables();
        AXT_EQ("map_4k_ok", M(0x400000, 0xABC000, AX_PTE_W | AX_PTE_NX, 1, 0), 0);
        AXT_EQ("map_4k_allocated_three_tables", tables() - before, 3);
        AXT_EQ("lookup_after_map_ok", L(0x400000, &r), 0);
        AXT_CHECK("lookup_fields", r.level == 1 && r.page_phys == 0xABC000 && r.phys == 0xABC000 && r.flags == (AX_PTE_P | AX_PTE_W | AX_PTE_NX) && (r.pte & AX_PTE_P));
        AXT_EQ("lookup_inside_page_keeps_offset", (L(0x400123, &r), r.phys), 0xABC123);
        AXT_EQ("lookup_null_out_ok_when_mapped", L(0x400000, NULL), 0);
        AXT_EQ("map_adjacent_page_reuses_tables", (M(0x401000, 0xABD000, AX_PTE_W, 1, 0), tables() - before), 3);
        AXT_EQ("lookup_neighbour_independent", (L(0x401000, &r), r.page_phys), 0xABD000);
        AXT_EQ("map_other_pml4_slot_allocates_three_more", (M(0xFFFF800000000000ull, 0x1000, 0, 1, 0), tables() - before), 6);
        AXT_EQ("map_same_slot_exists", M(0x400000, 0x9000, AX_PTE_W, 1, 0), AX_WERR_EXIST);
        AXT_EQ("failed_map_leaves_old_mapping", (L(0x400000, &r), r.page_phys), 0xABC000);
        AXT_EQ("map_replace_overwrites_leaf", M(0x400000, 0x9000, AX_PTE_W, 1, AX_WALK_REPLACE), 0);
        AXT_EQ("replace_result_visible", (L(0x400000, &r), r.page_phys), 0x9000);
    }
    {
        /* canonical edge addresses */
        uint64_t v[] = { 0, 0x1000, 0x00007FFFFFFFF000ull, 0xFFFF800000000000ull, 0xFFFFFFFFFFFFF000ull, 0xFFFF8000001FF000ull };
        int ok = 1;
        fresh();
        for (unsigned i = 0; i < sizeof v / sizeof *v; i++) {
            if (M(v[i], 0x10000 + i * 0x1000, AX_PTE_W, 1, 0) != 0) ok = 0;
        }
        for (unsigned i = 0; i < sizeof v / sizeof *v; i++) if (L(v[i], &r) != 0 || r.page_phys != 0x10000 + i * 0x1000) ok = 0;
        AXT_CHECK("edge_canonical_addresses_roundtrip", ok);
        AXT_EQ("last_canonical_user_plus_page_is_noncanonical", M(0x0000800000000000ull, 0x1000, 0, 1, 0), AX_WERR_INVAL);
    }

    /* ================= argument validation ================= */
    fresh();
    AXT_EQ("map_misaligned_virt_4k", M(0x1001, 0x1000, 0, 1, 0), AX_WERR_INVAL);
    AXT_EQ("map_misaligned_phys_4k", M(0x1000, 0x1001, 0, 1, 0), AX_WERR_INVAL);
    AXT_EQ("map_misaligned_virt_2m", M(0x1000, 0x200000, 0, 2, 0), AX_WERR_INVAL);
    AXT_EQ("map_misaligned_phys_2m", M(0x200000, 0x201000, 0, 2, 0), AX_WERR_INVAL);
    AXT_EQ("map_misaligned_virt_1g", M(0x200000, 0x40000000, 0, 3, 0), AX_WERR_INVAL);
    AXT_EQ("map_misaligned_phys_1g", M(0x40000000, 0x200000, 0, 3, 0), AX_WERR_INVAL);
    AXT_EQ("map_phys_at_2_pow_52", M(0x1000, 1ull << 52, 0, 1, 0), AX_WERR_INVAL);
    AXT_EQ("map_phys_just_below_2_pow_52_ok", M(0x1000, (1ull << 52) - 0x1000, 0, 1, 0), 0);
    AXT_EQ("map_level_0", M(0x1000, 0x1000, 0, 0, 0), AX_WERR_INVAL);
    AXT_EQ("map_level_4", M(0x1000, 0x1000, 0, 4, 0), AX_WERR_INVAL);
    AXT_EQ("map_unknown_flag_bit", M(0x2000, 0x1000, 1ull << 10, 1, 0), AX_WERR_INVAL);
    AXT_EQ("map_unknown_flag_bit_52", M(0x2000, 0x1000, 1ull << 52, 1, 0), AX_WERR_INVAL);
    AXT_EQ("map_noncanonical", M(0x0001000000000000ull, 0x1000, 0, 1, 0), AX_WERR_INVAL);
    AXT_EQ("rejected_maps_allocated_nothing_visible", L(0x2000, NULL), AX_WERR_NOENT);
    AXT_EQ("unmap_bad_level", U(0x1000, 0, 0, NULL), AX_WERR_INVAL);
    AXT_EQ("unmap_misaligned", U(0x1001, 1, 0, NULL), AX_WERR_INVAL);
    AXT_EQ("unmap_noncanonical", U(0x0001000000000000ull, 1, 0, NULL), AX_WERR_INVAL);
    AXT_EQ("protect_bad_level", P(0x1000, 4, 0, 0, 0), AX_WERR_INVAL);

    /* ================= table flags ================= */
    fresh();
    M(0x10000000, 0x1000, AX_PTE_W, 1, 0);                      /* kernel mapping first */
    {
        uint64_t p4 = *(uint64_t *)fake_p2v(root);
        AXT_CHECK("kernel_map_tables_are_pw_without_user", (p4 & AX_PTE_P) && (p4 & AX_PTE_W) && !(p4 & AX_PTE_U));
        M(0x10001000, 0x2000, AX_PTE_W | AX_PTE_U, 1, 0);        /* user mapping under same tables */
        p4 = *(uint64_t *)fake_p2v(root);
        AXT_CHECK("user_map_adds_u_to_existing_tables", (p4 & AX_PTE_U) != 0);
        M(0x10002000, 0x3000, AX_PTE_W, 1, 0);                   /* kernel mapping must not strip it */
        p4 = *(uint64_t *)fake_p2v(root);
        AXT_CHECK("later_kernel_map_does_not_remove_u", (p4 & AX_PTE_U) != 0);
        AXT_CHECK("leaf_u_follows_its_own_flags", (L(0x10000000, &r), !(r.flags & AX_PTE_U)) && (L(0x10001000, &r), (r.flags & AX_PTE_U)));
        uint64_t t = *(uint64_t *)fake_p2v(ax_pte_get_phys(p4, 0));
        AXT_CHECK("intermediate_entries_never_nx", !(p4 & AX_PTE_NX) && !(t & AX_PTE_NX));
        M(0x20000000, 0x4000, AX_PTE_NX, 1, 0);
        p4 = *(uint64_t *)fake_p2v(root);
        AXT_CHECK("nx_leaf_does_not_set_nx_on_tables", !(p4 & AX_PTE_NX));
    }

    /* ================= huge pages ================= */
    fresh();
    {
        uint64_t va2 = 0x40200000ull, pa2 = 0x80000000ull + 0x200000;
        AXT_EQ("map_2m_ok", M(va2, pa2, AX_PTE_W | AX_PTE_NX | AX_PTE_PAT | AX_PTE_A | AX_PTE_D | AX_PTE_OWNED | AX_PTE_G, 2, 0), 0);
        AXT_EQ("map_2m_allocated_two_tables", tables(), 2);   /* PDPT + PD, no PT */
        AXT_EQ("lookup_2m_middle", L(va2 + 0x123456, &r), 0);
        AXT_CHECK("lookup_2m_fields", r.level == 2 && r.page_phys == pa2 && r.phys == pa2 + 0x123456 &&
                  r.flags == (AX_PTE_P | AX_PTE_W | AX_PTE_NX | AX_PTE_PAT | AX_PTE_A | AX_PTE_D | AX_PTE_OWNED | AX_PTE_G));
        AXT_EQ("lookup_2m_last_byte", (L(va2 + 0x1FFFFF, &r), r.phys), pa2 + 0x1FFFFF);
        AXT_EQ("lookup_just_past_2m_page_unmapped", L(va2 + 0x200000, NULL), AX_WERR_NOENT);
        AXT_EQ("map_4k_inside_2m_exists", M(va2 + 0x5000, 0x9000, 0, 1, 0), AX_WERR_EXIST);
        AXT_EQ("map_2m_over_2m_exists", M(va2, 0x400000, 0, 2, 0), AX_WERR_EXIST);
        AXT_EQ("map_2m_replace_same_size", M(va2, 0x400000, AX_PTE_W, 2, AX_WALK_REPLACE), 0);
        AXT_EQ("map_2m_replace_visible", (L(va2, &r), r.page_phys), 0x400000);
        M(va2, pa2, AX_PTE_W | AX_PTE_NX | AX_PTE_PAT | AX_PTE_A | AX_PTE_D | AX_PTE_OWNED | AX_PTE_G, 2, AX_WALK_REPLACE);

        uint64_t va1 = 0x1C0000000ull, pa1 = 0x240000000ull;
        AXT_EQ("map_1g_ok", M(va1, pa1, AX_PTE_W | AX_PTE_PAT, 3, 0), 0);
        AXT_EQ("lookup_1g_far_offset", (L(va1 + 0x3FFFFFFF, &r), r.phys), pa1 + 0x3FFFFFFF);
        AXT_CHECK("lookup_1g_level_and_pat", L(va1 + 0x2000, &r) == 0 && r.level == 3 && (r.flags & AX_PTE_PAT));
        AXT_EQ("map_2m_inside_1g_exists", M(va1 + 0x200000, 0x400000, 0, 2, 0), AX_WERR_EXIST);
        AXT_EQ("map_1g_over_table_exists", (M(0x100000000ull + 0x1000, 0x2000, 0, 1, 0), M(0x100000000ull, 0x40000000ull, 0, 3, 0)), AX_WERR_EXIST);
    }

    /* ================= split ================= */
    fresh();
    {
        uint64_t va = 0x40200000ull, pa = 0x80200000ull;
        uint64_t fl = AX_PTE_W | AX_PTE_U | AX_PTE_NX | AX_PTE_PAT | AX_PTE_A | AX_PTE_D | AX_PTE_OWNED | AX_PTE_PCD;
        M(va, pa, fl, 2, 0);
        uint64_t t0 = tables();
        AXT_EQ("split_2m_ok", ax_walk_split(&OPS, root, va + 0x7000), 0);
        AXT_EQ("split_allocates_one_table", tables() - t0, 1);
        int ok = 1;
        for (uint64_t i = 0; i < 512; i++) {
            if (L(va + i * 0x1000 + 0x10, &r) != 0 || r.level != 1 || r.page_phys != pa + i * 0x1000 || r.phys != pa + i * 0x1000 + 0x10 || r.flags != (fl | AX_PTE_P)) { ok = 0; break; }
        }
        AXT_CHECK("split_2m_yields_512_identical_4k_pages_with_all_flags", ok);
        AXT_CHECK("split_user_leaf_keeps_user_on_new_table", (*(uint64_t *)fake_p2v(ax_pte_get_phys(((uint64_t *)fake_p2v(ax_pte_get_phys(((uint64_t *)fake_p2v(ax_pte_get_phys(((uint64_t *)fake_p2v(root))[0], 0)))[(va >> 30) & 511], 0)))[(va >> 21) & 511], 0))) != 0);
        AXT_EQ("split_non_huge_inval", ax_walk_split(&OPS, root, va), AX_WERR_INVAL);
        AXT_EQ("split_unmapped_inval", ax_walk_split(&OPS, root, 0x7000000000ull), AX_WERR_INVAL);
        AXT_EQ("split_noncanonical_inval", ax_walk_split(&OPS, root, 0x0001000000000000ull), AX_WERR_INVAL);

        uint64_t g = 0x1C0000000ull, gp = 0x240000000ull;
        M(g, gp, AX_PTE_W | AX_PTE_PAT | AX_PTE_D, 3, 0);
        AXT_EQ("split_1g_ok", ax_walk_split(&OPS, root, g + 0x300000), 0);
        ok = 1;
        for (uint64_t i = 0; i < 512; i++)
            if (L(g + i * 0x200000 + 0x20, &r) != 0 || r.level != 2 || r.page_phys != gp + i * 0x200000 || r.flags != (AX_PTE_P | AX_PTE_W | AX_PTE_PAT | AX_PTE_D)) { ok = 0; break; }
        AXT_CHECK("split_1g_yields_512_2m_pages_keeping_pat_and_dirty", ok);
    }

    /* ================= map into huge with SPLIT ================= */
    fresh();
    {
        uint64_t va = 0x40200000ull, pa = 0x80200000ull;
        M(va, pa, AX_PTE_W, 2, 0);
        AXT_EQ("map_4k_in_2m_with_split_alone_hits_the_new_slot", M(va + 0x3000, 0xF000, AX_PTE_W, 1, AX_WALK_SPLIT), AX_WERR_EXIST);
        AXT_CHECK("split_side_effect_keeps_mapping_equivalent", (L(va + 0x3000, &r), r.level == 1 && r.page_phys == pa + 0x3000) && (L(va + 0x4000, &r), r.page_phys == pa + 0x4000));
        AXT_EQ("map_4k_in_split_2m_with_replace", M(va + 0x3000, 0xF000, AX_PTE_W, 1, AX_WALK_SPLIT | AX_WALK_REPLACE), 0);
        AXT_EQ("replaced_page_points_to_new_frame", (L(va + 0x3000, &r), r.page_phys), 0xF000);
        AXT_EQ("other_pages_untouched_after_split_replace", (L(va + 0x3000 + 0x1000, &r), r.page_phys), pa + 0x4000);
    }

    /* ================= unmap ================= */
    fresh();
    {
        M(0x400000, 0xAB000, AX_PTE_W | AX_PTE_NX, 1, 0);
        uint64_t live = fake_pt_live(), old = 0;
        AXT_EQ("unmap_ok", U(0x400000, 1, 0, &old), 0);
        AXT_EQ("unmap_returns_old_entry", old, ax_pte_make(0xAB000, AX_PTE_P | AX_PTE_W | AX_PTE_NX, 1));
        AXT_EQ("unmapped_is_noent", L(0x400000, NULL), AX_WERR_NOENT);
        AXT_EQ("unmap_never_frees_tables", fake_pt_live(), live);
        AXT_EQ("unmap_twice_noent", U(0x400000, 1, 0, NULL), AX_WERR_NOENT);
        AXT_EQ("unmap_never_mapped_noent", U(0x7000000000ull, 1, 0, NULL), AX_WERR_NOENT);
        AXT_EQ("unmap_null_old_ok", (M(0x400000, 0x1000, 0, 1, 0), U(0x400000, 1, 0, NULL)), 0);
        AXT_EQ("remap_after_unmap_needs_no_replace", M(0x400000, 0x2000, 0, 1, 0), 0);

        uint64_t va = 0x40200000ull, pa = 0x80200000ull;
        M(va, pa, AX_PTE_W, 2, 0);
        AXT_EQ("unmap_4k_inside_2m_without_split_inval", U(va + 0x5000, 1, 0, NULL), AX_WERR_INVAL);
        AXT_EQ("failed_unmap_leaves_2m_intact", (L(va + 0x5000, &r), r.level), 2);
        AXT_EQ("unmap_wrong_size_on_table_inval", (M(0x600000, 0x1000, 0, 1, 0), U(0x600000, 2, 0, NULL)), AX_WERR_INVAL);
        AXT_EQ("unmap_4k_inside_2m_with_split_ok", U(va + 0x5000, 1, AX_WALK_SPLIT, &old), 0);
        AXT_EQ("split_unmap_old_entry_is_that_page", ax_pte_get_phys(old, 1), pa + 0x5000);
        AXT_EQ("only_that_page_gone", L(va + 0x5000, NULL), AX_WERR_NOENT);
        int ok = 1;
        for (uint64_t i = 0; i < 512; i++) { if (i == 5) continue; if (L(va + i * 0x1000, &r) != 0 || r.page_phys != pa + i * 0x1000) ok = 0; }
        AXT_CHECK("other_511_pages_survive_split_unmap", ok);
        AXT_EQ("unmap_2m_leaf_directly", (M(0x80000000ull, 0x200000, 0, 2, 0), U(0x80000000ull, 2, 0, &old)), 0);
        AXT_CHECK("unmap_2m_old_has_ps", (old & AX_PTE_PS) != 0);
    }

    /* ================= protect ================= */
    fresh();
    {
        M(0x400000, 0xAB000, AX_PTE_W | AX_PTE_NX | AX_PTE_A | AX_PTE_D, 1, 0);
        AXT_EQ("protect_clear_w_set_u", P(0x400000, 1, AX_PTE_U, AX_PTE_W, 0), 0);
        L(0x400000, &r);
        AXT_CHECK("protect_changed_flags_preserved_ad_and_phys", r.flags == (AX_PTE_P | AX_PTE_U | AX_PTE_NX | AX_PTE_A | AX_PTE_D) && r.page_phys == 0xAB000);
        AXT_EQ("protect_clear_nx", (P(0x400000, 1, 0, AX_PTE_NX, 0), L(0x400000, &r), (r.flags & AX_PTE_NX)), 0);
        AXT_EQ("protect_set_and_clear_same_bit_clear_wins", (P(0x400000, 1, AX_PTE_G, AX_PTE_G, 0), L(0x400000, &r), (r.flags & AX_PTE_G)), 0);
        AXT_EQ("protect_noop_ok", P(0x400000, 1, 0, 0, 0), 0);
        AXT_EQ("protect_set_a_inval", P(0x400000, 1, AX_PTE_A, 0, 0), AX_WERR_INVAL);
        AXT_EQ("protect_clear_d_inval", P(0x400000, 1, 0, AX_PTE_D, 0), AX_WERR_INVAL);
        AXT_EQ("protect_clear_p_inval", P(0x400000, 1, 0, AX_PTE_P, 0), AX_WERR_INVAL);
        AXT_EQ("protect_unknown_bit_inval", P(0x400000, 1, 1ull << 10, 0, 0), AX_WERR_INVAL);
        AXT_EQ("protect_unmapped_noent", P(0x500000, 1, AX_PTE_W, 0, 0), AX_WERR_NOENT);
        AXT_EQ("protect_does_not_read_wx_policy", P(0x400000, 1, AX_PTE_W, AX_PTE_NX, 0), 0);   /* W+X allowed here: policy is W10's */

        uint64_t va = 0x40200000ull, pa = 0x80200000ull;
        M(va, pa, AX_PTE_W | AX_PTE_PAT, 2, 0);
        AXT_EQ("protect_4k_in_2m_without_split_inval", P(va + 0x1000, 1, 0, AX_PTE_W, 0), AX_WERR_INVAL);
        AXT_EQ("protect_whole_2m_clear_w", P(va, 2, 0, AX_PTE_W, 0), 0);
        AXT_CHECK("protect_2m_keeps_pat_and_phys", (L(va, &r), r.level == 2 && (r.flags & AX_PTE_PAT) && !(r.flags & AX_PTE_W) && r.page_phys == pa));
        AXT_EQ("protect_4k_in_2m_with_split", P(va + 0x1000, 1, AX_PTE_W, 0, AX_WALK_SPLIT), 0);
        AXT_CHECK("only_that_page_is_writable", (L(va + 0x1000, &r), (r.flags & AX_PTE_W)) && (L(va + 0x2000, &r), !(r.flags & AX_PTE_W)) && (L(va, &r), !(r.flags & AX_PTE_W)));
        AXT_EQ("protect_level_mismatch_on_table_inval", P(0x400000, 2, AX_PTE_W, 0, 0), AX_WERR_INVAL);
    }

    /* ================= out of memory ================= */
    fresh();
    {
        fake_pt_fail_after(0);
        AXT_EQ("map_nomem_first_table", M(0x400000, 0x1000, 0, 1, 0), AX_WERR_NOMEM);
        fake_pt_fail_after(UINT64_MAX);
        AXT_EQ("nomem_mapped_nothing", L(0x400000, NULL), AX_WERR_NOENT);
        fake_pt_fail_after(1);
        AXT_EQ("map_nomem_second_table", M(0x400000, 0x1000, 0, 1, 0), AX_WERR_NOMEM);
        fake_pt_fail_after(UINT64_MAX);
        AXT_EQ("nomem_partial_tables_reused_on_retry", M(0x400000, 0x1000, 0, 1, 0), 0);
        AXT_EQ("retry_visible", (L(0x400000, &r), r.page_phys), 0x1000);
        M(0x40200000ull + 0x40000000, 0x80200000ull, AX_PTE_W, 2, 0);
        uint64_t va = 0x40200000ull + 0x40000000;
        fake_pt_fail_after(0);
        AXT_EQ("split_nomem", ax_walk_split(&OPS, root, va), AX_WERR_NOMEM);
        AXT_EQ("map_into_huge_with_split_nomem", M(va + 0x1000, 0x5000, 0, 1, AX_WALK_SPLIT | AX_WALK_REPLACE), AX_WERR_NOMEM);
        AXT_EQ("unmap_with_split_nomem", U(va + 0x1000, 1, AX_WALK_SPLIT, NULL), AX_WERR_NOMEM);
        AXT_EQ("protect_with_split_nomem", P(va + 0x1000, 1, 0, AX_PTE_W, AX_WALK_SPLIT), AX_WERR_NOMEM);
        fake_pt_fail_after(UINT64_MAX);
        AXT_CHECK("failed_splits_leave_huge_page_intact", (L(va + 0x1000, &r), r.level == 2 && r.page_phys == 0x80200000ull));
        AXT_EQ("no_pt_allocator_errors_so_far", fake_pt_errors(), 0);
    }


#ifndef AX_TEST_NO_RECLAIM   /* build against a walker without ax_walk_map_reclaim/ax_walk_prune */
    /* ================= reclaim and prune (W01 251d4ba) ================= */
    fresh();
    {
        uint64_t va = 0x40200000ull;
        M(va, 0x1000, AX_PTE_W, 1, 0); U(va, 1, 0, NULL);
        uint64_t live = fake_pt_live();
        AXT_EQ("plain_map_2m_over_emptied_pt_still_exist", M(va, 0x200000, AX_PTE_W, 2, AX_WALK_REPLACE), AX_WERR_EXIST);
        AXT_EQ("reclaim_without_free_fn_is_plain_map", ax_walk_map_reclaim(&OPS, NULL, root, va, 0x200000, AX_PTE_W, 2, AX_WALK_REPLACE), AX_WERR_EXIST);
        AXT_EQ("reclaim_without_replace_exist", ax_walk_map_reclaim(&OPS, free_fn, root, va, 0x200000, AX_PTE_W, 2, 0), AX_WERR_EXIST);
        AXT_EQ("failed_reclaims_freed_nothing", fake_pt_live(), live);
        AXT_EQ("reclaim_replaces_empty_pt_with_2m_leaf", ax_walk_map_reclaim(&OPS, free_fn, root, va, 0x200000, AX_PTE_W, 2, AX_WALK_REPLACE), 0);
        AXT_EQ("reclaim_freed_exactly_the_pt", live - fake_pt_live(), 1);
        AXT_CHECK("reclaimed_mapping_is_a_2m_leaf", L(va + 0x1234, &r) == 0 && r.level == 2 && r.page_phys == 0x200000 && r.phys == 0x201234);
        AXT_EQ("reclaim_no_allocator_errors", fake_pt_errors(), 0);

        /* a table with ONE live entry must never be reclaimed */
        uint64_t v2 = 0x80400000ull;
        M(v2 + 0x5000, 0x9000, AX_PTE_W, 1, 0);
        live = fake_pt_live();
        AXT_EQ("reclaim_refuses_table_with_live_entry", ax_walk_map_reclaim(&OPS, free_fn, root, v2, 0x400000, AX_PTE_W, 2, AX_WALK_REPLACE), AX_WERR_EXIST);
        AXT_EQ("live_entry_untouched", (L(v2 + 0x5000, &r), r.page_phys), 0x9000);
        AXT_EQ("nothing_freed_for_live_table", fake_pt_live(), live);

        /* 1 GiB over an emptied PD whose PT was also emptied: PD still holds a table pointer, so it is NOT empty */
        uint64_t g = 0x100000000ull;
        M(g + 0x1000, 0x1000, 0, 1, 0); U(g + 0x1000, 1, 0, NULL);
        AXT_EQ("reclaim_1g_blocked_by_pd_pointing_to_empty_pt", ax_walk_map_reclaim(&OPS, free_fn, root, g, 0x40000000ull, 0, 3, AX_WALK_REPLACE), AX_WERR_EXIST);
        AXT_EQ("prune_bottom_up_frees_pt_then_pd_but_not_shared_pdpt", ax_walk_prune(&OPS, free_fn, root, g + 0x1000), 2);
        AXT_EQ("then_1g_reclaim_works_too", ax_walk_map_reclaim(&OPS, free_fn, root, g, 0x40000000ull, 0, 3, AX_WALK_REPLACE), 0);
        AXT_CHECK("1g_leaf_installed", L(g + 0x3FFFF000, &r) == 0 && r.level == 3);
    }
    fresh();
    {
        uint64_t va = 0x40200000ull;
        M(va, 0x1000, 0, 1, 0);
        AXT_EQ("prune_on_live_leaf_frees_nothing", ax_walk_prune(&OPS, free_fn, root, va), 0);
        AXT_EQ("prune_with_live_leaf_keeps_tables", tables(), 3);
        U(va, 1, 0, NULL);
        AXT_EQ("prune_null_free_fn_returns_0", ax_walk_prune(&OPS, NULL, root, va), 0);
        AXT_EQ("prune_null_free_fn_frees_nothing", tables(), 3);
        AXT_EQ("prune_frees_pt_pd_pdpt", ax_walk_prune(&OPS, free_fn, root, va), 3);
        AXT_EQ("prune_leaves_only_root", fake_pt_live(), 1);
        AXT_CHECK("root_page_never_freed", fake_pt_is_allocated(root));
        AXT_EQ("prune_twice_frees_nothing", ax_walk_prune(&OPS, free_fn, root, va), 0);
        AXT_EQ("prune_never_mapped_address", ax_walk_prune(&OPS, free_fn, root, 0x7000000000ull), 0);
        AXT_EQ("remap_after_prune_works", M(va, 0x2000, 0, 1, 0), 0);

        /* siblings keep shared tables alive */
        fresh();
        M(0x40200000ull, 0x1000, 0, 1, 0);          /* PT A in PD X */
        M(0x40400000ull, 0x2000, 0, 1, 0);          /* PT B in the same PD X */
        U(0x40200000ull, 1, 0, NULL);
        AXT_EQ("prune_frees_only_the_empty_pt_when_sibling_lives", ax_walk_prune(&OPS, free_fn, root, 0x40200000ull), 1);
        AXT_EQ("sibling_mapping_survives_prune", (L(0x40400000ull, &r), r.page_phys), 0x2000);
        U(0x40400000ull, 1, 0, NULL);
        AXT_EQ("prune_rest_after_last_sibling_gone", ax_walk_prune(&OPS, free_fn, root, 0x40400000ull), 3);
        AXT_EQ("no_errors_in_prune_tests", fake_pt_errors(), 0);
    }
    (void)OPS;

#endif
    (void)OPS;
    /* ================= best_level ================= */
    AXT_EQ("best_1g_when_aligned_and_long", ax_walk_best_level(0x40000000ull, 0x80000000ull, 0x40000000ull, 3), 3);
    AXT_EQ("best_capped_by_max_level", ax_walk_best_level(0x40000000ull, 0x80000000ull, 0x40000000ull, 2), 2);
    AXT_EQ("best_2m_when_len_too_short_for_1g", ax_walk_best_level(0x40000000ull, 0x80000000ull, 0x3FFFFFFF, 3), 2);
    AXT_EQ("best_4k_when_virt_misaligned_for_2m", ax_walk_best_level(0x40001000ull, 0x80000000ull, 0x400000, 3), 1);
    AXT_EQ("best_4k_when_phys_misaligned_for_2m", ax_walk_best_level(0x40000000ull, 0x80001000ull, 0x400000, 3), 1);
    AXT_EQ("best_4k_when_len_below_2m", ax_walk_best_level(0x40000000ull, 0x80000000ull, 0x1FF000, 3), 1);
    AXT_EQ("best_max_level_1", ax_walk_best_level(0x40000000ull, 0x80000000ull, 0x40000000ull, 1), 1);
    AXT_EQ("best_max_level_0", ax_walk_best_level(0x40000000ull, 0x80000000ull, 0x40000000ull, 0), 1);
    AXT_EQ("best_max_level_above_3_clamped", ax_walk_best_level(0x40000000ull, 0x80000000ull, 0x40000000ull, 9), 3);
    AXT_EQ("best_len_zero", ax_walk_best_level(0, 0, 0, 3), 1);

    /* ================= randomised model (4K pages in a sparse window + occasional 2M) ================= */
    fresh();
    {
        enum { NSLOT = 256, OPS_N = 30000 };
        static struct { int mapped; uint64_t phys, flags; } mod[NSLOT];
        /* slot -> virt: spread over several PML4/PDPT/PD slots */
        #define SVIRT(s) (((uint64_t)((s) & 3) << 39) | ((uint64_t)(((s) >> 2) & 3) << 30) | ((uint64_t)(((s) >> 4) & 3) << 21) | ((uint64_t)(((s) >> 6) & 3) << 12) | 0x1000000000ull)
        int bad = 0;
        for (int i = 0; i < OPS_N && bad < 5; i++) {
            unsigned s = rnd() % NSLOT; uint64_t v = SVIRT(s);
            switch (rnd() % 5) {
            case 0: case 1: {
                uint64_t ph = (uint64_t)(rnd() % 100000 + 1) * 0x1000, fl = combo(rnd()) & ~AX_PTE_P;
                int rc = M(v, ph, fl, 1, 0);
                if (mod[s].mapped ? rc != AX_WERR_EXIST : rc != 0) { bad++; break; }
                if (!mod[s].mapped) { mod[s].mapped = 1; mod[s].phys = ph; mod[s].flags = fl | AX_PTE_P; }
                break; }
            case 2: {
                uint64_t old = 0; int rc = U(v, 1, 0, &old);
                if (mod[s].mapped ? rc != 0 : rc != AX_WERR_NOENT) { bad++; break; }
                if (mod[s].mapped && ax_pte_get_phys(old, 1) != mod[s].phys) bad++;
                mod[s].mapped = 0;
                break; }
            case 3: {
                uint64_t set = combo(rnd()) & ~(AX_PTE_P | AX_PTE_A | AX_PTE_D), clr = combo(rnd()) & ~(AX_PTE_P | AX_PTE_A | AX_PTE_D);
                int rc = P(v, 1, set, clr, 0);
                if (mod[s].mapped ? rc != 0 : rc != AX_WERR_NOENT) { bad++; break; }
                if (mod[s].mapped) mod[s].flags = ((mod[s].flags | set) & ~clr) | AX_PTE_P;
                break; }
            default: {
                int rc = L(v + (rnd() & 0xFFF), &r);
                if (mod[s].mapped ? rc != 0 : rc != AX_WERR_NOENT) { bad++; break; }
                if (mod[s].mapped && (r.page_phys != mod[s].phys || r.flags != mod[s].flags || r.level != 1)) bad++;
                break; }
            }
        }
        AXT_EQ("random_ops_match_model", bad, 0);
        int fin = 0;
        for (unsigned s = 0; s < NSLOT; s++) { int rc = L(SVIRT(s), &r); if (mod[s].mapped ? (rc != 0 || r.page_phys != mod[s].phys || r.flags != mod[s].flags) : rc != AX_WERR_NOENT) fin++; }
        AXT_EQ("random_final_state_matches_model", fin, 0);
        AXT_EQ("random_no_allocator_errors", fake_pt_errors(), 0);
        AXT_CHECK("random_table_count_bounded", tables() <= 4 + 4 * 4 + 16 * 4 + 64 * 4 + 256);
    }
    fake_ptalloc_fini(); fake_phys_fini();
    AXT_END();
    return axt.fail ? 1 : 0;
}
#endif
