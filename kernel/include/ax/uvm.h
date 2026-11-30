/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/uvm.h - user virtual memory: brk, anonymous mmap, munmap for one process (T048, owner L04-W08).
 * v1, frozen with L04/L05. UNVERIFIED until run in QEMU.
 *
 * Stateless helpers over a per-process state record `struct ax_uvm_state` that L05 embeds BY VALUE in
 * struct ax_mm. The address space is an explicit parameter; there are no globals, no locks inside, nothing
 * sleeps. Callable with IRQs on and no proc lock held (the caller serialises one process's calls). Memory
 * comes only from ax_map_alloc (zeroed, OWNED frames), so ax_aspace_destroy frees every uvm page exactly
 * once: there is deliberately no uvm destroy (it would double free). Built only on ax_map_alloc, ax_unmap,
 * ax_translate (read only, to tell a hole from a loader mapping) and ax_user_range_valid.
 *
 * Return values are exactly what the dispatcher ops return (syscall_dispatch.h): brk -> the new or the
 * UNCHANGED break; mmap -> address or -AX_Exxx; munmap -> 0 or -AX_Exxx.
 *
 * POLICY (v1)
 *  - Page flags: RW = USER|WRITE (NX); RX = USER|EXEC; R = USER. Never GLOBAL/HUGE/UNCACHED.
 *    W+X is rejected here with -AX_EINVAL (map.c rejects it too; this is defence in depth, host testable).
 *    PROT_NONE is NOT supported in v1 (the map layer cannot express an unreadable present page): -AX_EINVAL.
 *    If the CPU has no NX the mapping still succeeds but user data is then executable: ONE ax_log line at first use.
 *  - CALLER OBLIGATIONS: ax_uvm_fork only after ax_aspace_clone SUCCEEDED; ax_uvm_init for a new image only after exec succeeded
 *    (a failed exec destroys the new space). A FAILED ax_unmap_user (walker corruption only) leaves regions[] unchanged for
 *    that region and returns -AX_EINVAL; a failed brk shrink returns the unchanged break and may leave the pages partly
 *    unmapped (later unmaps skip holes, so this is safe).
 *  - v1 LIMITS: PROT_NONE refused (T048b); munmap over a hole larger than AX_UVM_HOLE_SCAN_MAX pages (256 MiB) -> -AX_EINVAL (Linux: 0)
 *    and FIXED over such a range -> -AX_ENOMEM; the mmap cursor never reuses freed space above it; brk growth considers only
 *    regions above the brk area.
 *  - Check order in mmap (uvm-internal: the dispatcher already rejects len 0 and FIXED misalignment/below-MIN/out of range first,
 *    same errno families), first failing wins: flags (need PRIVATE|ANONYMOUS) -> prot (any bit outside R|W|X tested on the full
 *    64-bit value, W+X, PROT_NONE; W+X is -AX_EINVAL deliberately, Linux says EACCES) -> len 0 -> len bound (before rounding)
 *    -> FIXED alignment (EINVAL) -> FIXED below MIN (EPERM) -> FIXED range (ENOMEM) -> overlap / placement.
 *    A FIXED range longer than AX_UVM_HOLE_SCAN_MAX pages (cannot verify there is no loader mapping) -> -AX_ENOMEM.
 *    map.c's -ENODEV (NX present but EFER.NXE off) is returned as -AX_ENOMEM (cannot happen after ax_mm_cpu_init).
 *  - brk_start = page aligned end of the highest PT_LOAD (bss included), set by ax_uvm_init exactly, no guard added.
 *    An unaligned or out of range brk_start makes every later brk() fail with the unchanged break.
 *    brk grows page granular, zero filled RW NX; the break value itself is kept exact (not rounded).
 *    ANY failure returns the unchanged break. It never goes below brk_start, never touches an existing mapping
 *    (loader or uvm), never comes within AX_UVM_BRK_GAP (1 MiB) of the lowest mmap region or the mmap cursor.
 *  - mmap: MAP_PRIVATE|MAP_ANONYMOUS only (else -AX_EINVAL); other flag bits are ignored (Linux does); fd/off ignored.
 *    len is checked against the user range BEFORE rounding (-AX_ENOMEM), len 0 -> -AX_EINVAL.
 *    A non-FIXED hint is IGNORED in v1: the mapping is placed top-down from `mmap_cursor` (initially
 *    AX_USER_RANGE_MAX - 1 GiB), below every existing region, skipping regions and loader mappings.
 *    FIXED: addr must be page aligned (-AX_EINVAL), >= AX_USER_RANGE_MIN (-AX_EPERM), whole range in the user range
 *    (-AX_ENOMEM). It may replace uvm regions (cut then map; if the map then fails the old pages stay unmapped, as on
 *    Linux) but never the brk area or a loader mapping (-AX_ENOMEM). FIXED_NOREPLACE: any overlap -> -AX_EEXIST.
 *    Replace needs nregions + 2 <= AX_UVM_MAX_REGIONS (conservative). Adjacent regions are NOT merged: the cap counts mappings.
 *    mmap is atomic for non-FIXED: ax_map_alloc rolls back its own pages; state is updated only after it succeeded.
 *    FIXED over uvm regions cuts first: if the map then fails the state records the hole (regions[] and PTEs agree).
 *    brk shrink unmaps whole pages above the rounded new break (frames freed), so regrowth is zero filled.
 *    v1 LIMIT: freed holes are not reused and the cursor only moves down. The 1 GiB is only the gap kept free at the TOP
 *    (stack reserve); the window is the whole user VA below the cursor down to the brk gap (~128 TiB, about 3e10 single-page
 *    mmap/munmap pairs; measured by W11 in QEMU: 400000 pairs moved the cursor ~1.63 GB with no -ENOMEM). Reuse is T048b/c. The only global in uvm.c is the log-once flag for no-NX.
 *  - munmap: addr page aligned, len > 0 (else -AX_EINVAL), whole range inside the user range. Holes are fine (0, Linux).
 *    A range that touches the brk area or a loader mapping (a mapped page that uvm does not own) -> -AX_EINVAL and NOTHING
 *    is unmapped. Sub-ranges split a region; a split needs a free slot (-AX_ENOMEM, nothing done). Holes larger than
 *    AX_UVM_HOLE_SCAN_MAX pages cannot be verified -> -AX_EINVAL. ax_unmap is only ever called on ranges inside uvm regions.
 *  - Region cap AX_UVM_MAX_REGIONS (64): the 65th mapping -> -AX_ENOMEM.
 *  - mprotect: later (T048b). TODO(T048b): musl mallocng/pthread may use mmap(PROT_NONE)+mprotect(RW); decide on the evidence of the real dash/toybox syscall trace, not before.
 *    Do not use ax_protect for rollback (its second pass is not all-or-nothing).
 */
#ifndef AX_UVM_H
#define AX_UVM_H

#include <stdint.h>

#define AX_UVM_MAX_REGIONS   64
#define AX_UVM_MMAP_TOP_GAP  (1ull << 30)      /* initial mmap_cursor = AX_USER_RANGE_MAX - this */
#define AX_UVM_BRK_GAP       (1ull << 20)
#define AX_UVM_HOLE_SCAN_MAX (1ull << 16)      /* pages */

struct ax_uvm_region {
	uint64_t start;   /* page aligned */
	uint64_t len;     /* multiple of the page size, > 0 */
	uint32_t prot;    /* AX_PROT_READ | WRITE | EXEC */
	uint32_t pad;
};

struct ax_uvm_state {
	uint64_t brk_start;       /* 0 = invalid (brk always fails) */
	uint64_t brk_cur;
	uint64_t mmap_cursor;     /* next mmap goes below this */
	uint32_t nregions;
	uint32_t pad;
	struct ax_uvm_region regions[AX_UVM_MAX_REGIONS];   /* sorted by start, disjoint */
};

struct ax_aspace;

void     ax_uvm_init(struct ax_uvm_state *s, uint64_t brk_start);
/* Pure copy of the bookkeeping; cannot fail. The caller already did ax_aspace_clone(parent) for `child`. */
void     ax_uvm_fork(struct ax_uvm_state *child, const struct ax_uvm_state *parent);
uint64_t ax_uvm_brk(struct ax_uvm_state *s, struct ax_aspace *as, uint64_t addr);
int64_t  ax_uvm_mmap(struct ax_uvm_state *s, struct ax_aspace *as, uint64_t hint, uint64_t len,
                     uint64_t prot, uint64_t flags);
int64_t  ax_uvm_munmap(struct ax_uvm_state *s, struct ax_aspace *as, uint64_t addr, uint64_t len);

#endif
