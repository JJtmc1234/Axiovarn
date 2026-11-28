/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/hhdm_nx.h - make the higher-half direct map non-executable (T034 fix F1, L04-W03). */
#ifndef AX_HHDM_NX_H
#define AX_HHDM_NX_H
#include <stdint.h>

/* Limine hands the kernel an HHDM mapped read/write/EXECUTE over all of RAM. Data frames never need X
 * through the HHDM (the kernel image runs from its own mapping at AX_KIMAGE_BASE), so this sets XD
 * (bit 63) on every present leaf entry of the live tables whose address lies in [hhdm_offset,
 * AX_MMIO_BASE): 4 KiB, 2 MiB and 1 GiB leaves, in place, no splitting (XD is a per-leaf bit, so a
 * large page just becomes NX as a whole). Intermediate entries are not touched. CR0.WP is unchanged.
 * Then flushes the local TLB. Must run once on the BSP after ax_paging_init and before other CPUs run
 * (no TLB shootdown yet: UNVERIFIED on SMP and real hardware).
 * Returns the number of leaves changed (>= 0), or -1 if EFER.NXE is off (setting XD would then fault
 * with a reserved-bit #PF, so nothing is touched). *already_nx, if not NULL, gets the count of leaves
 * that were already NX. */
int64_t ax_hhdm_enforce_nx(uint64_t hhdm_offset, uint64_t *already_nx);

#endif
