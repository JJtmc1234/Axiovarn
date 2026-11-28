/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite arch_x86_64_lapic. UNVERIFIED (not yet run in QEMU). Owner: L04-W05.
 * Plugs into W13's ax_arch_selftest() (test_x86_64.c) and test.mk; uses test_axv.h markers.
 * Cases: mode_xapic|mode_x2apic (reports which mode ran), id_read, apic_base_enabled,
 * svr_enabled, version_sane, tpr_zero, eoi (self-IPI: ISR set before EOI, clear after),
 * spurious_counter_wired. Also prints one plain "lapic: ..." info line (not an AXV-TEST line). */
#ifdef AXV_SELFTEST
#include "test_axv.h"
#include <ax/irq.h>
#include "lapic.h"

#define MSR_APIC_BASE  0x1B
#define LAPIC_REG_ISR0 0x100	/* 8 x 32-bit, 16 bytes apart */
#define ICR_SELF       (1u << 18)	/* destination shorthand: self */
#define ICR_ASSERT     (1u << 14)

static void t_cpuid(uint32_t leaf, uint32_t *a, uint32_t *b, uint32_t *c, uint32_t *d)
{
	__asm__ volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}

static void t_puth(uint32_t v)
{
	static const char hex[] = "0123456789abcdef";
	axv_puts("0x");
	for (int i = 28; i >= 0; i -= 4)
		axv_putc(hex[(v >> i) & 0xF]);
}

static void t_puth64(uint64_t v)
{
	static const char hex[] = "0123456789abcdef";
	axv_puts("0x");
	for (int i = 60; i >= 0; i -= 4)
		axv_putc(hex[(v >> i) & 0xF]);
}

static int isr_set(uint8_t vec)
{
	return (lapic_read(LAPIC_REG_ISR0 + 0x10u * (vec >> 5)) >> (vec & 31)) & 1;
}

static volatile unsigned eoi_hits;
static volatile int isr_before, isr_after;
static uint8_t eoi_vec;

static void eoi_handler(struct ax_regs *r, void *arg)
{
	(void)r; (void)arg;
	isr_before = isr_set(eoi_vec);	/* in service until we EOI */
	ax_irq_eoi();
	isr_after = isr_set(eoi_vec);
	eoi_hits++;
}

unsigned axv_test_lapic(void)
{
	struct axv_suite s;
	axv_begin(&s, "arch_x86_64_lapic");

	int x2 = lapic_is_x2apic();
	uint32_t id = lapic_id(), ver = lapic_version();

	/* Plain info line for humans; the case name below carries the mode for the harness. */
	axv_puts("lapic: mode="); axv_puts(x2 ? "x2apic" : "xapic");
	axv_puts(" id="); axv_putu(id);
	axv_puts(" ver="); t_puth(ver);
	axv_puts(" apic_base_msr="); t_puth64(ax_rdmsr(MSR_APIC_BASE));
	if (x2)
		axv_puts(" (x2apic, no MMIO)");
	else {
		axv_puts(" mmio_phys="); t_puth((uint32_t)lapic_phys_base());
	}
	axv_puts("\n");
	axv_pass(&s, x2 ? "mode_x2apic" : "mode_xapic");

	/* id_read: matches what CPUID reports for this CPU. */
	uint32_t a, b, c, d, cpuid_id;
	t_cpuid(0, &a, &b, &c, &d);
	if (a >= 0xB) { t_cpuid(0xB, &a, &b, &c, &d); cpuid_id = d; }	/* x2APIC id, EDX */
	else { t_cpuid(1, &a, &b, &c, &d); cpuid_id = b >> 24; }
	if (!x2) cpuid_id &= 0xFF;
	axv_check(&s, "id_read", id == cpuid_id);

	uint64_t base = ax_rdmsr(MSR_APIC_BASE);
	axv_check(&s, "apic_base_enabled",
		  (base & (1u << 11)) && ((base >> 10) & 1u) == (uint64_t)x2);

	uint32_t svr = lapic_read(LAPIC_REG_SVR);
	axv_check(&s, "svr_enabled",
		  (svr & LAPIC_SVR_ENABLE) && (svr & 0xFF) == LAPIC_SPURIOUS_VECTOR);

	axv_check(&s, "version_sane", (ver & 0xFF) >= 0x10 && (ver & 0xFF) <= 0x20);
	axv_check(&s, "tpr_zero", lapic_read(LAPIC_REG_TPR) == 0);

	/* eoi: self-IPI; vector must be in service until EOI and clear after. */
	int v = ax_irq_alloc_vector();
	if (v < 32 || v > 254) {
		axv_fail(&s, "eoi");
	} else {
		eoi_vec = (uint8_t)v; eoi_hits = 0; isr_before = 0; isr_after = 1;
		if (ax_irq_register_noeoi((uint8_t)v, eoi_handler, 0) != 0) {
			axv_fail(&s, "eoi");
		} else {
			ax_sti();
			lapic_write(LAPIC_REG_ICR_LO, ICR_SELF | ICR_ASSERT | (uint32_t)v);
			uint64_t c0 = ax_rdtsc();
			while (!eoi_hits && ax_rdtsc() - c0 < 4000000000ULL)
				;
			axv_check(&s, "eoi", eoi_hits == 1 && isr_before == 1 && isr_after == 0);
		}
	}

	/* spurious_counter_wired: irq.c must register vector 0xFF (noeoi) and call
	 * lapic_spurious_note(). A software int $0xFF exercises that path. */
	uint64_t before = lapic_spurious_count();
	__asm__ volatile("int $0xFF");
	axv_check(&s, "spurious_counter_wired", lapic_spurious_count() == before + 1);

	axv_end(&s);
	return s.fail;
}

#endif /* AXV_SELFTEST */
