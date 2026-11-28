/* SPDX-License-Identifier: GPL-3.0-only */
/* PIT channel 2 one-shot timing. Gate on port 0x61 bit 0, OUT readback on bit 5. */
#include <ax/refclk.h>
#include "refclk_hw.h"

#define PIT_CMD  0x43
#define PIT_CH2  0x42
#define PORT_B   0x61

#ifndef AX_PIT_SPIN_LIMIT
#define AX_PIT_SPIN_LIMIT 200000000ull   /* generous; a working PIT finishes in at most ~55 ms */
#endif

int ax_pit_measure(uint32_t ticks, uint64_t *tsc_delta)
{
	if (ticks == 0 || ticks > 0xFFFF)
		return -1;
	/* Interrupts off for the window: a handler that runs after OUT rises but before the second
	 * rdtsc would stretch the measured TSC delta and inflate the frequency. NMI/SMI cannot be
	 * masked; the median in tsc.c handles those. Restored only if IF was set on entry. */
	unsigned long irq = rc_irq_save();
	uint8_t port_b = rc_inb(PORT_B);
	uint8_t base = port_b & (uint8_t)~0x03;             /* gate low, speaker off */
	rc_outb(PORT_B, base);
	rc_outb(PIT_CMD, 0xB0);                    /* ch2, lobyte/hibyte, mode 0, binary */
	rc_outb(PIT_CH2, (uint8_t)(ticks & 0xFF));
	rc_outb(PIT_CH2, (uint8_t)(ticks >> 8));
	uint64_t t0 = rc_rdtsc();
	rc_outb(PORT_B, base | 0x01);              /* gate high: counting starts */
	uint64_t spins = 0;
	int rc = 0;
	while (!(rc_inb(PORT_B) & 0x20)) {
		if (++spins > AX_PIT_SPIN_LIMIT) { rc = -1; break; }
		rc_pause();
	}
	uint64_t t1 = rc_rdtsc();
	rc_outb(PORT_B, port_b & (uint8_t)~0x03);       /* restore: gate low, speaker off */
	rc_irq_restore(irq);
	if (rc)
		return -1;
	if (tsc_delta)
		*tsc_delta = t1 - t0;
	return 0;
}

int ax_pit_wait_us(uint32_t us)
{
	if (us > 50000)
		return -1;
	uint32_t ticks = (uint32_t)((uint64_t)us * AX_PIT_HZ / 1000000u);
	if (ticks == 0)
		ticks = 1;
	return ax_pit_measure(ticks, 0);
}
