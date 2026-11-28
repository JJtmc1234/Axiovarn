/* SPDX-License-Identifier: GPL-3.0-only */
/* HPET main counter access. Registers: 0x00 capabilities, 0x10 config, 0xF0 main counter. */
#include <ax/refclk.h>

static volatile uint64_t *hpet_regs;
static uint64_t hpet_freq;
static int hpet_64bit;

static inline uint64_t rd(uint32_t off) { return *(volatile uint64_t *)((volatile uint8_t *)hpet_regs + off); }
static inline void wr(uint32_t off, uint64_t v) { *(volatile uint64_t *)((volatile uint8_t *)hpet_regs + off) = v; }

int ax_hpet_init(volatile void *mmio)
{
	if (!mmio)
		return -1;
	hpet_regs = mmio;
	uint64_t cap = rd(0x00);
	uint64_t hz = ax_hpet_hz_from_cap(cap);
	if (!hz || cap == ~0ull) {         /* all-ones: nothing decoded at this address */
		hpet_regs = 0;
		return -1;
	}
	hpet_freq = hz;
	hpet_64bit = !!(cap & (1ull << 13));
	wr(0x10, rd(0x10) | 1);            /* ENABLE_CNF: start main counter */
	return 0;
}

int ax_hpet_present(void) { return hpet_regs != 0; }
uint64_t ax_hpet_hz(void) { return hpet_freq; }

uint64_t ax_hpet_read(void)
{
	if (!hpet_regs)
		return 0;
	uint64_t v = rd(0xF0);
	return hpet_64bit ? v : (v & 0xFFFFFFFFull);
}

int ax_hpet_is_64bit(void) { return hpet_64bit; }
