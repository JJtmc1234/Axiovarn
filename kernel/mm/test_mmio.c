/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite mm_mmio: ax_mmio_map of LAPIC, IOAPIC and HPET pages. UNVERIFIED. Owner: L04-W13.
 * map_idempotent/offset_preserved come from W06's draft contract, not ax/mmio.h on int: drop if the final API differs.
 * ax_mmio_unmap is not in the int header, so no unmap case yet.
 * Targets QEMU (q35/pc): LAPIC 0xFEE00000, IOAPIC 0xFEC00000, HPET 0xFED00000. */
#ifdef AXV_SELFTEST
#include "test_mm.h"
#include "../arch/x86_64/test_axv.h"
#include <ax/mmio.h>
#include <ax/mm_cpu.h>
#include <ax/mmio_limit.h>

#define LAPIC_PHYS  0xFEE00000ULL
#define IOAPIC_PHYS 0xFEC00000ULL
#define HPET_PHYS   0xFED00000ULL
#define MSR_APIC_BASE 0x1B
#define APIC_BASE_X2APIC (1ULL << 10)

static inline uint32_t rd32(volatile void *base, uint32_t off)
{
	return *(volatile uint32_t *)((volatile uint8_t *)base + off);
}

unsigned axv_test_mmio(void)
{
	struct axv_suite s;
	axv_begin(&s, "mm_mmio");

	/* LAPIC page */
	volatile void *l = ax_mmio_map(LAPIC_PHYS, 0x1000);
	axv_check(&s, "map_lapic_nonnull", l != 0);
	axv_check(&s, "map_idempotent", l && ax_mmio_map(LAPIC_PHYS, 0x1000) == l);

	/* page offset must be preserved */
	volatile void *lo = ax_mmio_map(LAPIC_PHYS + 0x30, 0x10);
	axv_check(&s, "offset_preserved", l && lo == (volatile void *)((volatile uint8_t *)l + 0x30));

	if (l) {
		uint64_t base = ax_rdmsr(MSR_APIC_BASE);
		if (base & APIC_BASE_X2APIC) {
			/* MMIO window is disabled in x2APIC mode; use the MSR view instead. */
			uint32_t ver = (uint32_t)ax_rdmsr(0x803);
			axv_skip(&s, "lapic_mmio_read_x2apic_mode");
			axv_check(&s, "lapic_version_sane", (ver & 0xFF) >= 0x10 && (ver & 0xFF) <= 0x20);
		} else {
			uint32_t ver = rd32(l, 0x30);
			axv_check(&s, "lapic_version_sane", (ver & 0xFF) >= 0x10 && (ver & 0xFF) <= 0x20);
			uint32_t id = rd32(l, 0x20) >> 24;
			uint32_t id2 = rd32(l, 0x20) >> 24;
			axv_check(&s, "lapic_id_stable", id == id2);
		}
	} else {
		axv_skip(&s, "lapic_version_sane");
	}

	/* IOAPIC: IOREGSEL at +0, IOWIN at +0x10; reg 1 = version, bits 23:16 max redirection entry */
	volatile void *io = ax_mmio_map(IOAPIC_PHYS, 0x1000);
	axv_check(&s, "map_ioapic_nonnull", io != 0);
	if (io) {
		*(volatile uint32_t *)io = 1;
		uint32_t v = rd32(io, 0x10);
		axv_check(&s, "ioapic_version_sane", (v & 0xFF) >= 0x11 && (v & 0xFF) <= 0x20 && ((v >> 16) & 0xFF) >= 1);
	} else {
		axv_skip(&s, "ioapic_version_sane");
	}

	/* HPET: capability register at +0; bits 63:32 = period fs (nonzero, <= 100 ns), 31:16 vendor */
	volatile void *h = ax_mmio_map(HPET_PHYS, 0x1000);
	axv_check(&s, "map_hpet_nonnull", h != 0);
	if (h) {
		uint32_t lo_ = rd32(h, 0x00), hi = rd32(h, 0x04);
		if (lo_ == 0xFFFFFFFFu && hi == 0xFFFFFFFFu)
			axv_skip(&s, "hpet_capability_sane");	/* no HPET on this machine */
		else
			axv_check(&s, "hpet_capability_sane", hi != 0 && hi <= 100000000u && (lo_ >> 16) != 0);
	} else {
		axv_skip(&s, "hpet_capability_sane");
	}

	/* Physical range limit is the CPU address width, not a fixed 512 GiB (L04-W06).
	 * Nothing needs to exist at these addresses: mapping only writes PTEs. */
	{
		unsigned eb = ax_mmio_eff_bits(ax_mm_cpu_caps()->phys_bits);
		uint64_t lim = 1ull << eb;
		axv_check(&s, "phys_at_cpu_width_rejected", ax_mmio_map(lim, 16) == 0);
		axv_check(&s, "phys_crossing_cpu_width_rejected", ax_mmio_map(lim - 8, 16) == 0);
		axv_check(&s, "ro_above_cpu_width_rejected", ax_phys_map_ro(lim, 16) == 0);
		axv_check(&s, "overflow_rejected", ax_mmio_map(~0ull - 8, 64) == 0);
		void *top = ax_mmio_map(lim - 0x1000, 0x1000);
		axv_check(&s, "last_page_below_width_maps", top != 0);
		if (top)
			ax_mmio_unmap(top, 0x1000);
		if (eb >= 46) {
			void *hi = ax_mmio_map(0x380000000000ull, 0x4000);   /* where OVMF put a virtio-net BAR4 */
			axv_check(&s, "high_bar_0x380000000000_maps", hi != 0);
			axv_check(&s, "high_bar_offset_idempotent",
			          hi && ax_mmio_map(0x380000000000ull + 0x10, 4) == (void *)((char *)hi + 0x10));
			if (hi) {
				ax_mmio_unmap((char *)hi + 0x10, 4);
				ax_mmio_unmap(hi, 0x4000);
			}
		} else {
			axv_skip(&s, "high_bar_0x380000000000_maps");
		}
	}

	axv_end(&s);
	return s.fail;
}
#endif
