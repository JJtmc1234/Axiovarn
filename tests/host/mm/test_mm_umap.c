// SPDX-License-Identifier: MIT
// T048 (L04-W10): range-checked ax_unmap_user / ax_protect_user, run against the real map.c.
// Host-tested, not QEMU-verified. The stubs are copied from test_mm_map.c (separate binary, no clash).
#include "../axtest.h"
#include "../nocore.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <ax/pmm.h>
#include <ax/paging.h>
#include <ax/walk.h>
#include <ax/mm_cpu.h>
#include <ax/elf.h>
#include <ax/exec.h>
#include "fake_phys.h"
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
static unsigned flushes __attribute__((unused)); static uint64_t last_flush __attribute__((unused));
void ax_tlb_flush_page(uint64_t v) { flushes++; last_flush = v; }

struct ax_aspace { uint64_t root; };
static struct ax_aspace *cur_as;
struct ax_aspace *ax_aspace_current(void) { return cur_as; }
uint64_t ax_aspace_root_phys(const struct ax_aspace *as) { return as->root; }

static void *w_p2v(uint64_t p, void *c) { (void)c; return fake_p2v(p); }
static int w_alloc(uint64_t *p, void *c) { (void)c; uint64_t x = ax_page_alloc(0, 0); if (!x) return AX_WERR_NOMEM; *p = x; return 0; }
__attribute__((unused)) static const struct ax_walk_ops WOPS = { .phys_to_virt = w_p2v, .alloc_table = w_alloc, .ctx = 0 };

static struct ax_aspace *new_as(void)
{
    struct ax_aspace *a = malloc(sizeof *a);
    a->root = ax_page_alloc(0, AX_ALLOC_ZERO);
    return a;
}


#define UW (AX_USER_MIN + 0x100000ull)
struct axt_state axt;

static uint64_t free_pages(void) { struct ax_pmm_stats s; ax_pmm_get_stats(&s); return s.free_pages[0] + s.free_pages[1] + s.free_pages[2]; }

int main(void)
{
    ax_test_nocore();
    AXT_BEGIN("host_mm_umap");
    fake_phys_fini();
    static const struct ax_region REG[] = { { 1 * MIB, 17 * MIB, AX_ZONE_DMA32 } };
    if (fake_phys_init(1ull << 30) != 0 || fake_phys_back(1 * MIB, 16 * MIB) != 0 ||
        ax_pmm_init(REG, 1, fake_hhdm_offset(), NULL, 0, 0) != AX_PMM_OK) {
        AXT_CHECK("environment_ready", 0); AXT_END(); return 1;
    }
    struct ax_aspace *as = new_as();
    uint64_t ph, ph2; uint32_t fl, fl2;
    const uint32_t UF = AX_MAP_USER | AX_MAP_WRITE;
    const uint32_t UX = AX_MAP_USER | AX_MAP_EXEC;
    const uint64_t KV = AX_KERNEL_BASE + 0x200000ull;

    /* ---- every range W02 PINNED as accepted by the raw functions is -EINVAL through the wrappers ---- */
    AXT_EQ("setup_kernel_page", ax_map_alloc(as, KV, 0x1000, AX_MAP_WRITE), 0);
    AXT_EQ("kpage_translate", ax_translate(as, KV, &ph, &fl), 0);
    AXT_EQ("unmap_user_below_min", ax_unmap_user(as, 0x1000, 0x1000), -EINVAL_);
    AXT_EQ("unmap_user_zero_page", ax_unmap_user(as, 0, 0x1000), -EINVAL_);
    AXT_EQ("unmap_user_min_minus_page", ax_unmap_user(as, AX_USER_MIN - 0x1000, 0x1000), -EINVAL_);
    AXT_EQ("unmap_user_guard_at_max", ax_unmap_user(as, AX_USER_MAX, 0x1000), -EINVAL_);
    AXT_EQ("unmap_user_straddle_max", ax_unmap_user(as, AX_USER_MAX - 0x1000, 0x2000), -EINVAL_);
    AXT_EQ("unmap_user_noncanonical", ax_unmap_user(as, 0x0000800000000000ull, 0x1000), -EINVAL_);
    AXT_EQ("unmap_user_kernel_half", ax_unmap_user(as, KV, 0x1000), -EINVAL_);
    AXT_EQ("unmap_user_kernel_base", ax_unmap_user(as, AX_KERNEL_BASE, 0x1000), -EINVAL_);
    AXT_EQ("protect_user_below_min", ax_protect_user(as, 0x1000, 0x1000, UF), -EINVAL_);
    AXT_EQ("protect_user_guard_at_max", ax_protect_user(as, AX_USER_MAX, 0x1000, UF), -EINVAL_);
    AXT_EQ("protect_user_kernel_half_user_flags", ax_protect_user(as, KV, 0x1000, UF), -EINVAL_);
    AXT_EQ("protect_user_kernel_half_kernel_flags", ax_protect_user(as, KV, 0x1000, AX_MAP_WRITE), -EINVAL_);   /* the PIN case: raw ax_protect accepts */
    AXT_EQ("protect_user_kernel_half_flags_0", ax_protect_user(as, KV, 0x1000, 0), -EINVAL_);
    AXT_EQ("kpage_untouched", ax_translate(as, KV, &ph2, &fl2), 0);
    AXT_CHECK("kpage_same_phys_and_flags", ph == ph2 && fl == fl2);
    AXT_EQ("kpage_still_writable_kernel", fl2 & (AX_MAP_USER | AX_MAP_WRITE), AX_MAP_WRITE);
    ax_unmap(as, KV, 0x1000);

    /* ---- length overflow and alignment, both wrappers ---- */
    static const uint64_t BADLEN[] = { (uint64_t)-4096, (uint64_t)-1, 0x8000000000000000ull, 0xFFFFFFFFFFFFE000ull,
                                       0x7FFFFFFFFFFFF000ull, (uint64_t)0 - 4095, (uint64_t)0 - UW };
    int bad = 0;
    for (unsigned i = 0; i < sizeof BADLEN / sizeof *BADLEN; i++) {
        if (ax_unmap_user(as, UW, (size_t)BADLEN[i]) == 0) bad++;
        if (ax_protect_user(as, UW, (size_t)BADLEN[i], UF) == 0) bad++;
        if (ax_unmap_user(as, 0xFFFFFFFFFFFFF000ull, (size_t)BADLEN[i]) == 0) bad++;
    }
    AXT_EQ("huge_len_rejected", bad, 0);
    AXT_EQ("wrap_virt_high", ax_unmap_user(as, 0xFFFFFFFFFFFFF000ull, 0x2000), -EINVAL_);
    AXT_EQ("len_zero_unmap", ax_unmap_user(as, UW, 0), -EINVAL_);
    AXT_EQ("len_zero_protect", ax_protect_user(as, UW, 0, UF), -EINVAL_);
    AXT_EQ("virt_unaligned_unmap", ax_unmap_user(as, UW + 1, 0x1000), -EINVAL_);
    AXT_EQ("len_unaligned_unmap", ax_unmap_user(as, UW, 0x1001), -EINVAL_);
    AXT_EQ("virt_unaligned_protect", ax_protect_user(as, UW + 0x800, 0x1000, UF), -EINVAL_);
    AXT_EQ("len_unaligned_protect", ax_protect_user(as, UW, 0x800, UF), -EINVAL_);

    /* ---- valid use, including the exact edges, and frame accounting ---- */
    uint64_t before = free_pages();
    AXT_EQ("map_first_page", ax_map_alloc(as, AX_USER_MIN, 0x1000, UF), 0);
    AXT_EQ("map_last_page", ax_map_alloc(as, AX_USER_MAX - 0x1000, 0x1000, UF), 0);
    AXT_EQ("map_mid", ax_map_alloc(as, UW, 0x4000, UF), 0);
    AXT_EQ("protect_first_page_rx", ax_protect_user(as, AX_USER_MIN, 0x1000, UX), 0);
    AXT_EQ("protect_last_page_ro", ax_protect_user(as, AX_USER_MAX - 0x1000, 0x1000, AX_MAP_USER), 0);
    AXT_EQ("first_rx_flags", ({ ax_translate(as, AX_USER_MIN, &ph, &fl); fl & (AX_MAP_USER | AX_MAP_WRITE | AX_MAP_EXEC); }), UX);
    AXT_EQ("last_ro_flags", ({ ax_translate(as, AX_USER_MAX - 0x1000, &ph, &fl); fl & (AX_MAP_USER | AX_MAP_WRITE | AX_MAP_EXEC); }), AX_MAP_USER);
    AXT_EQ("protect_mid_ok", ax_protect_user(as, UW, 0x4000, UX), 0);
    AXT_EQ("unmap_hole_ok", ax_unmap_user(as, UW + 0x10000, 0x2000), 0);   /* hole: nothing mapped, still 0 */
    AXT_EQ("unmap_first_page", ax_unmap_user(as, AX_USER_MIN, 0x1000), 0);
    AXT_EQ("first_gone", ax_translate(as, AX_USER_MIN, &ph, NULL), -ENOENT_);
    AXT_EQ("unmap_last_page", ax_unmap_user(as, AX_USER_MAX - 0x1000, 0x1000), 0);
    AXT_EQ("unmap_mid", ax_unmap_user(as, UW, 0x4000), 0);
    (void)before;
    uint64_t steady = free_pages();   /* page-table frames of the first cycle stay allocated; a second identical cycle must not change the count */
    AXT_EQ("cycle2_map", ax_map_alloc(as, AX_USER_MIN, 0x1000, UF) | ax_map_alloc(as, AX_USER_MAX - 0x1000, 0x1000, UF) | ax_map_alloc(as, UW, 0x4000, UF), 0);
    AXT_CHECK("cycle2_took_frames", free_pages() == steady - 6);
    AXT_EQ("cycle2_unmap", ax_unmap_user(as, AX_USER_MIN, 0x1000) | ax_unmap_user(as, AX_USER_MAX - 0x1000, 0x1000) | ax_unmap_user(as, UW, 0x4000), 0);
    AXT_CHECK("no_data_frames_leaked", free_pages() == steady);

    /* ---- W+X and the USER flag ---- */
    AXT_EQ("map_for_wx", ax_map_alloc(as, UW, 0x2000, UF), 0);
    AXT_EQ("protect_user_wx_rejected", ax_protect_user(as, UW, 0x2000, AX_MAP_USER | AX_MAP_WRITE | AX_MAP_EXEC), -EINVAL_);
    AXT_EQ("wx_left_flags_unchanged", ({ ax_translate(as, UW, &ph, &fl); fl & (AX_MAP_USER | AX_MAP_WRITE | AX_MAP_EXEC); }), UF);
    AXT_EQ("protect_user_without_user_flag", ax_protect_user(as, UW, 0x2000, AX_MAP_WRITE), -EINVAL_);
    AXT_EQ("protect_user_flags_0", ax_protect_user(as, UW, 0x2000, 0), -EINVAL_);
    AXT_EQ("nouser_left_flags_unchanged", ({ ax_translate(as, UW, &ph, &fl); fl & (AX_MAP_USER | AX_MAP_WRITE | AX_MAP_EXEC); }), UF);
    AXT_EQ("protect_user_bad_flag_bits", ax_protect_user(as, UW, 0x2000, AX_MAP_USER | 0x80000000u), -EINVAL_);

    /* ---- all-or-nothing: a hole in the middle changes nothing ---- */
    AXT_EQ("punch_hole", ax_unmap_user(as, UW + 0x1000, 0x1000), 0);      /* UW mapped, UW+1pg hole */
    AXT_EQ("protect_with_hole", ax_protect_user(as, UW, 0x2000, UX), -ENOENT_);
    AXT_EQ("first_page_still_rw", ({ ax_translate(as, UW, &ph, &fl); fl & (AX_MAP_USER | AX_MAP_WRITE | AX_MAP_EXEC); }), UF);
    AXT_EQ("protect_with_hole_at_start", ax_protect_user(as, UW - 0x1000, 0x2000, UX), -ENOENT_);
    AXT_EQ("page_after_hole_still_rw", ({ ax_translate(as, UW, &ph, &fl); fl & (AX_MAP_USER | AX_MAP_WRITE | AX_MAP_EXEC); }), UF);
    AXT_EQ("cleanup", ax_unmap_user(as, UW, 0x2000), 0);

    free(as);
    fake_phys_fini();
    AXT_END();
    return axt.fail ? 1 : 0;
}
