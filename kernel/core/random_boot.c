/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/core/random_boot.c - early boot seeding of the kernel RNG (T020, L16-W03).
 *
 * Sources, in order:
 *  1. Hardware (W01, entropy_hw_collect, AX_ENTHW_POLICY_DEFAULT, set by L16/W01): RDSEED,
 *     RDRAND, TSC jitter. Only res.credit_bits counts. Where no credited source works (e.g.
 *     TCG, or a build with the STRICT policy under a hypervisor) the state stays
 *     unseeded/weak on purpose. If no source works, entropy_hw_fallback
 *     material is mixed with 0 credit.
 *  2. Bootloader-supplied data: Limine gives NO random bytes. We mix in what it does
 *     hand over (HHDM offset, RSDP address, memory map) as personalization only.
 *     These values are not secret and are credited 0 bits.
 *  3. The TSC at this point, also credited 0 bits.
 * If no hardware source works, the RNG stays unseeded or weak and the boot line says so.
 */
#include <stddef.h>
#include <stdint.h>
#include <ax/printk.h>
#include <ax/boot.h>
#include <ax/random.h>
#include <ax/types.h>
#include <ax/entropy_hw.h>
#include <ax/random_boot.h>

#define HW_SEED_BYTES 64u

static uint64_t rdtsc_now(void)
{
	uint32_t lo, hi;
	__asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
	return ((uint64_t)hi << 32) | lo;
}

static const char *state_name(unsigned s)
{
	return s == 2 ? "seeded" : s == 1 ? "weak" : "unseeded";
}

static unsigned printed_state;
static uint64_t printed_mask;

unsigned random_boot_printed_state(void) { return printed_state; }
uint64_t random_boot_printed_mask(void) { return printed_mask; }

void random_boot_init(void)
{
	uint8_t hw[HW_SEED_BYTES];
	struct entropy_hw_result res;
	size_t i;
	int hw_ok;

	for (i = 0; i < sizeof hw; i++)
		hw[i] = 0;
	res.flags = 0;
	res.credit_bits = 0;
	res.reserved = 0;

	rng_init();

	hw_ok = entropy_hw_collect(hw, sizeof hw, AX_ENTHW_POLICY_DEFAULT, &res) != 0;
	if (!hw_ok)
		entropy_hw_fallback(hw, sizeof hw);
	rng_add_entropy(hw, sizeof hw, hw_ok ? res.credit_bits : 0);
	rng_set_hw_source_mask(entropy_hw_source_mask());
	/* Do not leave seed material on the stack. */
	for (i = 0; i < sizeof hw; i++)
		((volatile uint8_t *)hw)[i] = 0;

	/* Bootloader data and TSC: personalization, zero credit. */
	{
		const struct ax_boot_info *bi = ax_boot_info();
		uint64_t v[3];
		size_t n = ax_boot_memmap_count();

		v[0] = bi->hhdm_offset;
		v[1] = bi->rsdp_phys;
		v[2] = rdtsc_now();
		rng_add_entropy(v, sizeof v, 0);
		for (i = 0; i < n; i++) {
			const struct ax_memmap_entry *e = ax_boot_memmap_entry(i);
			if (e)
				rng_add_entropy(e, sizeof *e, 0);
		}
	}

	{
		unsigned st = rng_seed_state();
		uint64_t mask = rng_hw_source_mask();

		/* The one seed-state line (format agreed with L16-W05 and L06). */
		printk("random: seed_state=%s sources=0x%llx\n", state_name(st),
		       (unsigned long long)mask);
		/* Detail line: no state word, so the seed-state line stays unique. */
		printk("rng: credited_bits=%u hw=%s%s%s bootloader_rng=none(limine gives none; hhdm/rsdp/memmap mixed, 0 bits)\n",
		       res.credit_bits, hw_ok ? "worked" : "NONE(fallback, 0 credit)",
		       (res.flags & AX_ENTHW_HYPERVISOR) ? " hypervisor" : "",
		       (res.flags & AX_ENTHW_UNTRUSTED) ? " some-credit-withheld" : "");
		if (st != 2)
			printk("rng: WARNING not fully seeded, rng_get_bytes fails until reseeded\n");
		printed_state = st;
		printed_mask = mask;
	}
#ifdef AX_BOOT_TEST
	random_selftest_run();
#endif
}
