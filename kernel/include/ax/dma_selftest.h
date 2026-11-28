/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/dma_selftest.h - T023 in-kernel DMA selftests (kernel/mm/dma_selftest.c, L11-W10).
 * Only defined when built with -DAX_DMA_SELFTEST=1. Both print AXV-TEST lines and return the failure count. */
/* Two ways to run, never both:
 *  - arch_init hook path (agents/L11-W10/arch_init-dma-selftest.patch): build with -DAX_DMA_SELFTEST=1. The "dma-timing"
 *    suite additionally needs -DAX_ARCH_ENABLE_INTERRUPTS=1; with interrupts off it silently prints no markers.
 *  - --wrap=kmain path (tests/qemu/dma.sh): own __wrap_kmain and mm_bringup, mm suite only.
 *    Must NEVER be combined with the arch_init hooks: mm would come up twice and the wrap path exits before arch_init. */
#ifndef AX_DMA_SELFTEST_H
#define AX_DMA_SELFTEST_H
int dma_selftest_mm(void);      /* after ax_pmm_init + ax_paging_init; no clock needed. Suite "dma" */
int dma_selftest_timing(void);  /* after ax_clock_init. Suite "dma-timing" */
#endif
