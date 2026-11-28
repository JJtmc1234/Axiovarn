/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/mm_nx_test.h - boot-time NX self-check (AXV-TEST suite mm_nx). Owner: L04-W14. */
#ifndef AX_MM_NX_TEST_H
#define AX_MM_NX_TEST_H

/* Needs ax_pmm_init, ax_paging_init and ax_mm_cpu_probe/init done on this CPU. Maps one
 * non-EXEC and one EXEC test page in the kernel space, checks flags and the raw PTE bit 63,
 * checks EFER.NXE, unmaps. Prints AXV-TEST lines (suite "mm_nx"). Returns the number of failures. */
int ax_mm_nx_selftest(void);

#endif
