/* arch_init - x86-64 early CPU/interrupt/timer bring-up. Owner: L04-W14.
 * Order is fixed by agents/L04/PLAN-T006.md. Glue only; drivers live in sibling files. */
#include <stddef.h>

/* Slice gating (L04/Archie): GDT, IDT and exceptions are always live. Everything that has not
 * been run on real QEMU yet (T005 memory bring-up, PIC, LAPIC, IOAPIC, IRQ dispatch, timer,
 * HPET) is compiled but only started when this is 1. Default 0. Override with
 * -DAX_ARCH_ENABLE_INTERRUPTS=1 (e.g. via AX_CONFIG_CFLAGS). */
#ifndef AX_ARCH_ENABLE_INTERRUPTS
#define AX_ARCH_ENABLE_INTERRUPTS 0
#endif
#include <ax/arch.h>
#include <ax/cpu.h>
#include "arch_internal.h"

#if AX_ARCH_ENABLE_INTERRUPTS
/* These headers come from sibling units not on every tree; only needed when enabled. */
#include <ax/alloc.h>        /* W06 T005: ax_pmm_init, struct ax_mem_region */
#include <ax/boot.h>
#include <ax/early_alloc.h>  /* W06 T005 */
#include <ax/irq.h>
#include <ax/lapic_timer.h>
#include <ax/mmio.h>         /* W06 T005 */
#include <ax/refclk.h>
#include <ax/time.h>
#include "madt_glue.h"   /* W06: ax_acpi_madt_init, ax_acpi_apply_nmi */
#include "lapic.h"       /* W05 (arch-private) */
#include "pic.h"         /* W04 */
#endif

#include <stdint.h>

/* TEMPORARY: not a mapper. T005's kernel/mm/mmio.c provides the real ax_mmio_map and its
 * strong definition overrides this one. Always compiled so lapic.c/ioapic.c link even while
 * init is gated off; it returns NULL, so IOAPIC/xAPIC init fail cleanly instead of faulting. */
__attribute__((weak)) void *ax_mmio_map(uint64_t phys, size_t len)
{ (void)phys; (void)len; return NULL; }

/* SLICE1 (W15): irq.c (W10) is not in this slice but idt.c always calls ax_irq_dispatch for
 * vectors >= 32. With the hardware path disabled no external interrupt is enabled, so reaching
 * this is a bug: report it loudly. Weak so irq.c's real dispatcher overrides it. */
__attribute__((weak)) void ax_irq_dispatch(struct ax_regs *r)
{
	ax_panic("unexpected interrupt vector %u: IRQ dispatch is not built in this slice",
	         (unsigned)r->vector);
}

#if AX_ARCH_ENABLE_INTERRUPTS
static uint64_t hhdm;

/* LAPIC spurious vector 0xFF: count it, never EOI (W05, lapic_spurious_note). */
static void lapic_spurious_irq(struct ax_regs *r, void *arg)
{
	(void)r; (void)arg;
	lapic_spurious_note();
}

/* T005 symbols (W06, kernel/mm/): weak references, so the kernel links before they exist;
 * if absent the T005 block in arch_init() is skipped with a log line. */
extern __typeof__(ax_early_alloc_init) ax_early_alloc_init __attribute__((weak));
extern __typeof__(ax_mmio_init) ax_mmio_init __attribute__((weak));
extern __typeof__(ax_pmm_init) ax_pmm_init __attribute__((weak));

#define AX_MAX_REGIONS 128

/* Convert L06's memmap (ax/boot.h) into W06's region list. ASSUMES W06 renames its
 * ax_mem_kind enumerators to AX_MEMK_* : today alloc.h and boot.h both define AX_MEM_USABLE
 * etc. and cannot be included together. The numeric values are identical by design. */
static size_t build_regions(struct ax_mem_region *out, size_t max)
{
	size_t n = ax_boot_memmap_count(), i, k = 0;

	for (i = 0; i < n && k < max; i++) {
		const struct ax_memmap_entry *e = ax_boot_memmap_entry(i);
		if (!e)
			break;
		out[k].base = e->base;
		out[k].length = e->length;
		out[k].kind = e->type;   /* same ordering for 0..7; see note above */
		k++;
	}
	return k;
}

/* Under base revision 4 only USABLE-ish and ACPI regions are in the HHDM; plain RESERVED
 * is not. True if [phys, phys+len) lies inside one memmap entry that the HHDM covers. */
static int hhdm_covers(uint64_t phys, uint64_t len)
{
	size_t n = ax_boot_memmap_count(), i;

	for (i = 0; i < n; i++) {
		const struct ax_memmap_entry *e = ax_boot_memmap_entry(i);
		if (!e || phys < e->base || phys + len > e->base + e->length)
			continue;
		return e->type == AX_MEM_ACPI_RECLAIMABLE || e->type == AX_MEM_ACPI_NVS ||
		       e->type == AX_MEM_USABLE || e->type == AX_MEM_BOOTLOADER_RECLAIMABLE ||
		       e->type == AX_MEM_KERNEL_AND_MODULES;
	}
	return 0;
}

#endif /* AX_ARCH_ENABLE_INTERRUPTS */

/* Optional live-IDT check (default off): -DAX_ARCH_EXCEPTION_SELFTEST=1. Executes int3 (default
 * handler logs and resumes) and ud2 (hook skips it) and prints AXV-TEST markers. (W15) */
#ifndef AX_ARCH_EXCEPTION_SELFTEST
#define AX_ARCH_EXCEPTION_SELFTEST 0
#endif
#if AX_ARCH_EXCEPTION_SELFTEST
#include <ax/exception.h>
#include <ax/printk.h>
static volatile int ud_hits;
static int ud_hook(struct ax_regs *r) { ud_hits++; r->rip += 2; return 1; }
static void exception_selftest(void)
{
	printk("AXV-TEST BEGIN arch_x86_64_idt\n");
	__asm__ volatile("int3");
	printk("AXV-TEST PASS arch_x86_64_idt.int3_resumes\n");
	ax_exception_set_hook(6, ud_hook);
	__asm__ volatile("ud2");
	ax_exception_set_hook(6, 0);
	printk("AXV-TEST %s arch_x86_64_idt.ud2_hook\n", ud_hits == 1 ? "PASS" : "FAIL");
	printk("AXV-TEST END arch_x86_64_idt pass=%d fail=%d skip=0\n", ud_hits == 1 ? 2 : 1, ud_hits == 1 ? 0 : 1);
}
#endif

void arch_init(void)
{
	ax_gdt_init();
	ax_idt_init();
	ax_exceptions_init();
#if !AX_ARCH_ENABLE_INTERRUPTS
	ax_log(AX_LOG_INFO, "arch: GDT/IDT/exceptions live; PIC/LAPIC/IOAPIC/IRQ/timer/HPET/T005 "
	       "disabled (AX_ARCH_ENABLE_INTERRUPTS=0)");
#if AX_ARCH_EXCEPTION_SELFTEST
	exception_selftest();
#endif
#else
	const struct ax_boot_info *bi = ax_boot_info();

	hhdm = bi->hhdm_offset;
	/* T005 memory bring-up, before any MMIO user (LAPIC xAPIC, IOAPIC, HPET). */
	if (ax_pmm_init && ax_early_alloc_init && ax_mmio_init) {
		static struct ax_mem_region regions[AX_MAX_REGIONS];
		size_t nreg = build_regions(regions, AX_MAX_REGIONS);

		if (ax_early_alloc_init(regions, nreg, hhdm) != 0)
			ax_panic("arch_init: no memory for early allocator");
		ax_mmio_init(hhdm);
		if (ax_pmm_init(regions, nreg, hhdm) != 0)
			ax_panic("arch_init: PMM init failed");
		/* heap (ax_kmalloc) is usable from here on */
	} else {
		ax_log(AX_LOG_WARN, "arch: T005 memory manager not linked, MMIO unavailable");
	}
	/* ACPI is optional: any failure is logged and we carry on with x2APIC/xAPIC + PIT.
	 * Never dereference the RSDP unless the memmap says the HHDM covers it. */
	if (bi->rsdp_phys == 0 || !hhdm_covers(bi->rsdp_phys, 36))
		ax_log(AX_LOG_WARN, "arch: RSDP %#lx absent or outside the HHDM, skipping MADT/IOAPIC",
		       (unsigned long)bi->rsdp_phys);
	else if (ax_acpi_madt_init(bi->rsdp_phys, hhdm) != 0)
		ax_log(AX_LOG_WARN, "arch: no usable MADT/IOAPIC, skipping");
	ax_pic_disable();
	ax_lapic_init(hhdm);
	ax_acpi_apply_nmi();   /* LINT0/1 NMI from the MADT, BSP */
	/* IOAPIC is MMIO and the HHDM does not map MMIO: needs ax_mmio_map() (ax/mmio.h, T005).
	 * Without it ax_ioapic_init() must fail, not fault. LAPIC timer and exceptions still work;
	 * only external device IRQs (ISA/IOAPIC) are unavailable. */
	if (ax_ioapic_init(hhdm) != 0)
		ax_log(AX_LOG_WARN, "arch: IOAPIC unavailable, external IRQs disabled");
	ax_irq_init();
	/* 8259 spurious vectors: handler must not EOI (W04). */
	ax_irq_register_noeoi(39, ax_pic_spurious_irq, 0);
	ax_irq_register_noeoi(47, ax_pic_spurious_irq, 0);
	ax_irq_register_noeoi(0xFF, lapic_spurious_irq, 0);   /* LAPIC spurious: no EOI */
	/* TODO(HPET): not wired. HPET is MMIO (needs ax_mmio_map) and needs an ACPI table lookup.
	 * ax_hpet_init() must NOT be called until then; the PIT is the reference clock. */
	if (ax_clock_init() != 0)
		ax_panic("arch_init: TSC calibration failed");
	ax_timer_init();   /* W11: starts the LAPIC timer via ax_lapic_timer_init() */
	ax_log(AX_LOG_INFO, "arch: init done, enabling interrupts");
	ax_sti();
#endif /* AX_ARCH_ENABLE_INTERRUPTS */
}
