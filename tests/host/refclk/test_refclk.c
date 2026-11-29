/* Host unit test (labelled "host", not QEMU) for the pure refclk math. */
#include <stdio.h>
#include <string.h>
#include <ax/refclk.h>
#include "../nocore.h"

static int fails, total;
#define CHECK(name, cond) do { total++; if (cond) printf("PASS %s\n", name); else { fails++; printf("FAIL %s\n", name); } } while (0)

int main(void)
{
	CHECK("cpuid15 normal", ax_tsc_hz_from_cpuid15(2, 168, 24000000) == 2016000000ull);
	CHECK("cpuid15 no crystal", ax_tsc_hz_from_cpuid15(2, 168, 0) == 0);
	CHECK("cpuid15 zero denom", ax_tsc_hz_from_cpuid15(0, 168, 24000000) == 0);
	CHECK("ticks 3GHz/20ms pit", ax_tsc_hz_from_ticks(60000000ull * 1000 / 1000, 23864, 1193182) > 0);
	uint64_t hz = ax_tsc_hz_from_ticks(2400000000ull / 50, 23864, 1193182); /* 20 ms at 2.4 GHz */
	CHECK("ticks within 0.1% of 2.4GHz", hz > 2397600000ull && hz < 2402400000ull);
	CHECK("ticks zero ref", ax_tsc_hz_from_ticks(100, 0, 1000) == 0);
	CHECK("ns 1s", ax_cycles_to_ns(3000000000ull, 3000000000ull) == 1000000000ull);
	CHECK("ns 1.5s", ax_cycles_to_ns(4500000000ull, 3000000000ull) == 1500000000ull);
	CHECK("ns huge no overflow", ax_cycles_to_ns(~0ull, 3000000000ull) == 6148914691236517205ull);
	CHECK("ns zero hz", ax_cycles_to_ns(5, 0) == 0);
	CHECK("hpet 14.318MHz", ax_hpet_hz_from_cap(69841279ull << 32) == 14318179ull);
	CHECK("hpet zero period", ax_hpet_hz_from_cap(0) == 0);
	CHECK("hpet period too big", ax_hpet_hz_from_cap(200000000ull << 32) == 0);

	unsigned char t[56] = { 'H', 'P', 'E', 'T', 56, 0, 0, 0, 1 };
	t[40] = 0; uint64_t base = 0xFED00000ull;
	for (int i = 0; i < 8; i++) t[44 + i] = base >> (8 * i);
	unsigned char s = 0; for (int i = 0; i < 56; i++) s += t[i];
	t[9] = (unsigned char)-s;
	uint64_t got = 0;
	CHECK("hpet table ok", ax_hpet_parse_table(t, 56, &got) == 0 && got == 0xFED00000ull);
	t[50] ^= 1;
	CHECK("hpet bad checksum", ax_hpet_parse_table(t, 56, &got) == -1);
	t[50] ^= 1; t[0] = 'X';
	CHECK("hpet bad sig", ax_hpet_parse_table(t, 56, &got) == -1);
	t[0] = 'H';
	CHECK("hpet short", ax_hpet_parse_table(t, 40, &got) == -1);
	printf("refclk host test: %d/%d passed\n", total - fails, total);
	return fails != 0;
}
