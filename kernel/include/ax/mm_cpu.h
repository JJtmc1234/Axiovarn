/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/mm_cpu.h - x86-64 CPU-side paging support (T005, owner L04-W05).
 * PAT layout and PTE cache bits, NX/EFER.NXE, CR0.WP, CR4.PGE, TLB and CR3 primitives,
 * CPUID capability probe. Pure CPU state: no allocation, no page-table walking.
 * UNVERIFIED until run in QEMU.
 *
 * Boot order: ax_mm_cpu_probe() once (BSP), then ax_mm_cpu_init() on every CPU BEFORE
 * any mapping that relies on UC/WC (ax_mmio_map) is created, and before the first
 * ax_map() with NX. APs call ax_mm_cpu_init() during their bring-up.
 */
#ifndef AX_MM_CPU_H
#define AX_MM_CPU_H

#include <stdbool.h>
#include <stdint.h>

/* ---- PTE bits (4-level paging) ---- */
#define AX_PTE_PRESENT   (1ull << 0)
#define AX_PTE_WRITE     (1ull << 1)
#define AX_PTE_USER      (1ull << 2)
#define AX_PTE_PWT       (1ull << 3)
#define AX_PTE_PCD       (1ull << 4)
#define AX_PTE_ACCESSED  (1ull << 5)
#define AX_PTE_DIRTY     (1ull << 6)
#define AX_PTE_PS        (1ull << 7)    /* PDE/PDPTE: 2 MiB / 1 GiB page */
#define AX_PTE_PAT_4K    (1ull << 7)    /* PAT bit in a 4 KiB PTE */
#define AX_PTE_PAT_LARGE (1ull << 12)   /* PAT bit in a 2 MiB / 1 GiB PDE/PDPTE */
#define AX_PTE_GLOBAL    (1ull << 8)    /* needs CR4.PGE (set by ax_mm_cpu_init) */
#define AX_PTE_NX        (1ull << 63)   /* ONLY valid if ax_mm_cpu_nx(); else it is a reserved bit => #PF */
#define AX_PTE_ADDR_MASK 0x000FFFFFFFFFF000ull

/*
 * PAT layout programmed into IA32_PAT: Limine-compatible, checked in QEMU. Index =
 * PAT<<2 | PCD<<1 | PWT.
 *   0 WB   1 WT   2 UC-   3 UC   4 WP   5 WC   6 UC-   7 UC
 * IA32_PAT at Limine handoff, read in QEMU before any of our init (W06): 0x10500070406
 * (index 6 = UC here, UC- in ours; unused). Index 5 = WC in both. (W13's 0x7010500070406 "handoff"
 * was read after ax_mm_cpu_init, so it is our own value, not Limine's.)
 * Limine maps the framebuffer with PAT|PWT (index 5 = WC); keeping index 5 = WC means those
 * mappings stay WC and nothing has to be remapped.
 *   WB  : none                       (default; all RAM)
 *   WT  : PWT
 *   UC- : PCD
 *   UC  : PCD|PWT                    (device MMIO: LAPIC, IOAPIC, HPET) <- strong uncached
 *   WP  : PAT                        (AX_PTE_PAT_4K or _LARGE)
 *   WC  : PAT|PWT                    (framebuffer)
 * Use ax_pte_cache_bits() instead of hand-picking bits.
 */
enum ax_cache_type {
	AX_CACHE_WB = 0,
	AX_CACHE_WC,
	AX_CACHE_UCMINUS,
	AX_CACHE_UC,
	AX_CACHE_WP,
	AX_CACHE_WT,
};

/* PTE cache-control bits for `type`. large = the entry is a 2 MiB/1 GiB page (PAT bit is
 * bit 12 there, bit 7 in a 4 KiB PTE). Never returns bits outside PWT|PCD|PAT. */
uint64_t ax_pte_cache_bits(enum ax_cache_type type, bool large);

/* Logical form for the page-table walker (W01 ax_walk_map/ax_walk_protect/ax_pte_make):
 * identical to ax_pte_cache_bits(type, false), PAT at bit 7. The walker itself moves PAT to
 * bit 12 on 2M/1G leaves. Use THIS from map code; never pass large=true bits to the walker. */
static inline uint64_t ax_pte_cache_bits_logical(enum ax_cache_type type)
{ return ax_pte_cache_bits(type, false); }

/* ---- capabilities (CPUID) ---- */
struct ax_mm_cpu_caps {
	bool nx;          /* CPUID 80000001h EDX[20] */
	bool pat;         /* CPUID 1 EDX[16] */
	bool pge;         /* CPUID 1 EDX[13] */
	bool page1g;      /* CPUID 80000001h EDX[26]: 1 GiB pages */
	bool pcid;        /* CPUID 1 ECX[17] */
	bool invpcid;     /* CPUID 7 EBX[10] */
	uint8_t phys_bits;  /* physical address width (default 36 if not reported) */
	uint8_t virt_bits;  /* linear address width (default 48) */
};

/* Fill the capability record. Safe to call more than once; BSP calls first. */
void ax_mm_cpu_probe(void);
const struct ax_mm_cpu_caps *ax_mm_cpu_caps(void);
/* True after ax_mm_cpu_init() enabled EFER.NXE on this system. W01: only emit AX_PTE_NX if so. */
extern bool ax_mm_cpu_nx_enabled;
static inline bool ax_mm_cpu_nx(void) { return ax_mm_cpu_nx_enabled; }

/* Per CPU. Programs IA32_PAT, sets EFER.NXE (if NX), CR0.WP, CR4.PGE (if PGE), then flushes
 * the TLB and write-back-invalidates caches because memory types changed.
 * Returns 0 on success, -1 if PAT is missing (UC/WC not selectable; only default types),
 * -2 if called before ax_mm_cpu_probe(). Interrupts should be off. */
int ax_mm_cpu_init(void);

/* ---- TLB / CR3 ---- */
static inline void ax_invlpg(uint64_t virt)
{ __asm__ volatile("invlpg (%0)" :: "r"(virt) : "memory"); }

static inline uint64_t ax_cr3_read(void)
{ uint64_t v; __asm__ volatile("mov %%cr3, %0" : "=r"(v)); return v; }

static inline void ax_cr3_write(uint64_t v)
{ __asm__ volatile("mov %0, %%cr3" :: "r"(v) : "memory"); }

/* Out-of-line single-page flush, local CPU (one invlpg). Same prototype as ax/paging.h
 * (W06), which map.c calls. Defined in mm_cpu.c. */
void ax_tlb_flush_page(uint64_t virt);

/* Flush all non-global TLB entries of this CPU (reload CR3). */
static inline void ax_tlb_flush_local(void)
{ ax_cr3_write(ax_cr3_read()); }

/* Flush everything incl. global entries (toggle CR4.PGE). If PGE is off, same as above. */
void ax_tlb_flush_all_local(void);

/* Not here: SMP TLB shootdown (needs IPIs; deferred, see paging.h). */

#endif
