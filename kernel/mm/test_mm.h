/* SPDX-License-Identifier: GPL-3.0-only */
/* mm QEMU selftests (T005). AXV-TEST marker format: docs/DECISIONS.md.
 * Owner: L04-W13. Compiled only with -DAXV_SELFTEST=1. Needs arch_init() done with the
 * T005 block (ax_pmm_init, ax_paging_init) and interrupts/exceptions live. */
#ifndef AX_MM_TEST_MM_H
#define AX_MM_TEST_MM_H

unsigned axv_test_mmio(void);
unsigned axv_test_pmm(void);
unsigned axv_test_map(void);
unsigned axv_test_aspace(void);
unsigned axv_test_copy(void);
unsigned axv_test_kstack(void);
unsigned axv_test_mm_kstack(void);   /* W08 */
unsigned axv_test_mm_copy(void);     /* W08 */
unsigned axv_test_pf(void);          /* arch/x86_64/test_pf.c: #PF + fixup */
unsigned axv_test_heap(void);

/* Runs all mm suites; returns total FAIL count. */
unsigned ax_mm_selftest(void);

#endif
