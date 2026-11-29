/* SPDX-License-Identifier: MIT */
#include <string.h>
#include "fake_hw.h"

#ifndef AX_REFCLK_HOST_TEST
#define AX_REFCLK_HOST_TEST 1
#endif
#include "../../../kernel/arch/x86_64/refclk_hw.h"

struct fake_hw fh;
static uint64_t gate_start, window_cycles;
static int gate_high, out_seen, cur_window = -1;
static uint8_t port_b;
static uint32_t pit_count;
static int pit_cmd_seen, pit_lo_seen;

void fake_hw_reset(void)
{
	memset(&fh, 0, sizeof(fh));
	fh.tsc_hz = 3.0e9;
	fh.iflag = 0;
	gate_start = window_cycles = 0;
	gate_high = out_seen = 0;
	cur_window = -1;
	port_b = 0;
	pit_count = 0;
	pit_cmd_seen = pit_lo_seen = 0;
}

uint64_t rc_rdtsc(void) { fh.tsc_now += 30; return fh.tsc_now; }
void rc_pause(void) { fh.tsc_now += 40; }

unsigned long rc_irq_save(void)
{
	unsigned long f = fh.iflag ? 0x200 : 0;
	fh.iflag = 0;
	fh.irq_saves++;
	return f;
}

void rc_irq_restore(unsigned long f)
{
	fh.irq_restores++;
	if (f & 0x200)
		fh.iflag = 1;
}

void rc_cpuid(uint32_t leaf, uint32_t sub, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d)
{
	(void)sub;
	*a = *b = *c = *d = 0;
	if (leaf == 0) *a = fh.maxleaf;
	else if (leaf == 0x15) { *a = fh.l15[0]; *b = fh.l15[1]; *c = fh.l15[2]; }
	else if (leaf == 0x16) *a = fh.l16_eax;
	else if (leaf == 0x80000000u) *a = 0x80000007u;
	else if (leaf == 0x80000007u) *d = fh.ext7_edx;
}

void rc_outb(uint16_t p, uint8_t v)
{
	fh.tsc_now += 1500;
	if (p == 0x43) { pit_cmd_seen = (v == 0xB0); pit_lo_seen = 0; }
	else if (p == 0x42 && pit_cmd_seen) {
		if (!pit_lo_seen) { pit_count = v; pit_lo_seen = 1; }
		else pit_count |= (uint32_t)v << 8;
	} else if (p == 0x61) {
		int was = gate_high;
		gate_high = v & 1;
		port_b = v;
		if (gate_high && !was) {
			gate_start = fh.tsc_now;
			window_cycles = (uint64_t)(fh.tsc_hz / 1193182.0 * pit_count);
			out_seen = 0;
			cur_window = fh.windows++;
		}
	}
}

uint8_t rc_inb(uint16_t p)
{
	fh.tsc_now += 1500;
	if (p != 0x61)
		return 0;
	uint8_t v = port_b & 0x03;
	if (gate_high) {
		if (fh.iflag)
			fh.poll_with_if++;
		if (!fh.pit_dead && fh.tsc_now >= gate_start + window_cycles) {
			if (!out_seen) {
				out_seen = 1;
				if (fh.iflag && fh.irq_stretch) {    /* an interrupt lands right after OUT rises */
					fh.tsc_now += fh.irq_stretch;
					fh.stretch_applied++;
				}
				int idx = cur_window;
				if (fh.njitter && fh.jitter_repeat) idx %= fh.njitter;
				if (idx >= 0 && idx < fh.njitter)       /* SMI: not maskable by cli */
					fh.tsc_now += window_cycles * (uint64_t)fh.jitter_pct[idx] / 100;
			}
			v |= 0x20;
		}
	}
	return v;
}
