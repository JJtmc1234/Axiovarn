/* SPDX-License-Identifier: MIT */
/* Fake CPU, TSC and PIT for host tests of pit.c/tsc.c (L04-W09). Host-tested, not QEMU-verified. */
#ifndef FAKE_HW_H
#define FAKE_HW_H
#include <stdint.h>

struct fake_hw {
	/* inputs */
	double tsc_hz;                 /* true TSC frequency */
	int pit_dead;                  /* OUT never rises */
	uint32_t maxleaf;              /* CPUID 0 eax */
	uint32_t l15[3];               /* CPUID 0x15 eax, ebx, ecx */
	uint32_t l16_eax;
	uint32_t ext7_edx;
	uint64_t irq_stretch;          /* cycles an interrupt adds if IF=1 when OUT is observed (once per window) */
	int jitter_pct[32];            /* extra % of the window length added per window (SMI model), indexed by window */
	int njitter;                   /* entries used; windows past it get 0, 0 means all windows clean */
	int jitter_repeat;             /* nonzero: schedule repeats forever */
	/* state / outputs */
	uint64_t tsc_now;
	int iflag;                     /* current IF */
	int windows;                   /* PIT windows started */
	int poll_with_if;              /* OUT polls made while IF=1 */
	int stretch_applied;
	int irq_saves, irq_restores;
};
extern struct fake_hw fh;
void fake_hw_reset(void);
#endif
