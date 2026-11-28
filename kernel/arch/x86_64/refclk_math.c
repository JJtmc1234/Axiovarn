/* SPDX-License-Identifier: GPL-3.0-only */
/* Pure reference clock math and ACPI HPET table validation. No hardware access. */
#include <ax/refclk.h>

uint64_t ax_tsc_hz_from_cpuid15(uint32_t eax, uint32_t ebx, uint32_t ecx)
{
	/* CPUID.15h: TSC = crystal(ecx) * ebx / eax. ecx == 0 means the crystal is not enumerated. */
	if (!eax || !ebx || !ecx)
		return 0;
	return (uint64_t)ecx * ebx / eax;
}

uint64_t ax_tsc_hz_from_ticks(uint64_t tsc_delta, uint64_t ref_ticks, uint64_t ref_hz)
{
	if (!ref_ticks || !ref_hz)
		return 0;
	/* tsc_delta/ref_ticks * ref_hz without overflow: split into whole and fractional parts. */
	uint64_t whole = tsc_delta / ref_ticks;
	uint64_t rem = tsc_delta % ref_ticks;
	/* rem < ref_ticks (<= 2^32 in practice) and ref_hz <= ~1.5e10, product fits in uint64_t. */
	return whole * ref_hz + rem * ref_hz / ref_ticks;
}

uint64_t ax_cycles_to_ns(uint64_t cycles, uint64_t hz)
{
	if (!hz)
		return 0;
	uint64_t sec = cycles / hz;
	uint64_t rem = cycles % hz;           /* rem < hz, hz up to ~18 GHz keeps rem * 1e9 < 2^64 */
	return sec * 1000000000ull + rem * 1000000000ull / hz;
}

uint64_t ax_hpet_hz_from_cap(uint64_t cap)
{
	uint32_t period_fs = (uint32_t)(cap >> 32);   /* femtoseconds per tick */
	/* Spec: period must be nonzero and at most 100 ns (0x05F5E100 fs). */
	if (!period_fs || period_fs > 100000000u)
		return 0;
	return 1000000000000000ull / period_fs;
}

int ax_hpet_parse_table(const void *table, size_t len, uint64_t *base_phys)
{
	const uint8_t *t = table;
	if (!t || len < 56)
		return -1;
	if (t[0] != 'H' || t[1] != 'P' || t[2] != 'E' || t[3] != 'T')
		return -1;
	uint32_t tlen = t[4] | (uint32_t)t[5] << 8 | (uint32_t)t[6] << 16 | (uint32_t)t[7] << 24;
	if (tlen < 56 || tlen > len)
		return -1;
	uint8_t sum = 0;
	for (uint32_t i = 0; i < tlen; i++)
		sum = (uint8_t)(sum + t[i]);
	if (sum)
		return -1;
	if (t[40] != 0)                  /* GAS address space id: 0 = system memory */
		return -1;
	uint64_t base = 0;
	for (int i = 7; i >= 0; i--)
		base = base << 8 | t[44 + i];
	if (!base)
		return -1;
	if (base_phys)
		*base_phys = base;
	return 0;
}
