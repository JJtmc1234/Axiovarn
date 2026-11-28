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
#include <ax/cpu_fpu.h>    /* W05: ax_cpu_fpu_init (SSE for ring 3) */
#include "arch_internal.h"

#ifndef AX_ARCH_MM_SELFTEST
#define AX_ARCH_MM_SELFTEST 0   /* 1: run the mm_nx AXV-TEST suite at boot (needs the gate on) */
#endif

#if AX_ARCH_ENABLE_INTERRUPTS
/* These headers come from sibling units not on every tree; only needed when enabled. */
#include <ax/boot.h>
#include <ax/early_alloc.h>  /* W06 T005: ax_early_alloc_pool */
#include <ax/mm.h>           /* W06 T005: ax_mm_early_init */
#include <ax/mm_cpu.h>        /* W05 T005: ax_mm_cpu_probe/init (PAT, EFER.NXE, CR0.WP) */
#include <ax/paging.h>        /* W06/W02: ax_paging_init */
#include <ax/mm_nx_test.h>    /* W14: ax_mm_nx_selftest */
#include <ax/irq.h>
#include <ax/lapic_timer.h>
#include <ax/memmap.h>       /* W11: ax_memmap_boot, struct ax_region */
#include <ax/mmio.h>         /* W06 T005 */
#include <ax/pmm.h>          /* W04: ax_pmm_init */
#include <ax/refclk.h>
#include <ax/time.h>
#include "madt_glue.h"   /* W06: ax_acpi_madt_init, ax_acpi_apply_nmi */
#include "lapic.h"       /* W05 (arch-private) */
#include "pic.h"         /* W04 */
#ifdef AXV_SELFTEST
#include "test_axv.h"     /* W13: ax_arch_selftest */
#endif
#endif

#include <stdint.h>

/* TEMPORARY: not a mapper. T005's kernel/mm/mmio.c provides the real ax_mmio_map and its
 * strong definition overrides this one. Always compiled so lapic.c/ioapic.c link even while
 * init is gated off; it returns NULL, so IOAPIC/xAPIC init fail cleanly instead of faulting. */
__attribute__((weak)) void *ax_mmio_map(uint64_t phys, size_t len)
{ (void)phys; (void)len; return NULL; }

#if AX_ARCH_ENABLE_INTERRUPTS
static uint64_t hhdm;

/* LAPIC spurious vector 0xFF: count it, never EOI (W05, lapic_spurious_note). */
static void lapic_spurious_irq(struct ax_regs *r, void *arg)
{
	(void)r; (void)arg;
	lapic_spurious_note();
}

/* T005 symbols (W06/W04, kernel/mm/): weak references, so the kernel links before they exist;
 * if absent the T005 block in arch_init() is skipped with a log line. */
extern __typeof__(ax_mm_early_init) ax_mm_early_init __attribute__((weak));
extern __typeof__(ax_mm_cpu_init) ax_mm_cpu_init __attribute__((weak));   /* W05, T005 */
extern __typeof__(ax_mm_cpu_probe) ax_mm_cpu_probe __attribute__((weak));
extern __typeof__(ax_phys_map_ro) ax_phys_map_ro __attribute__((weak));   /* W06; see madt_glue.c */
extern __typeof__(ax_pmm_init) ax_pmm_init __attribute__((weak));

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

void arch_init(void)
{
	ax_gdt_init();
	ax_idt_init();
	ax_exceptions_init();
	/* FPU/SSE state for user code (musl memset uses SSE). Always on: needs only CPUID and
	 * CR0/CR4. Every AP must call it in its entry path before running user code. A failure
	 * does not stop the kernel (it is built without SSE), but user programs will #UD. */
	if (ax_cpu_fpu_init() != 0)
		ax_log(AX_LOG_ERR, "arch: FPU/SSE init failed; user code using SSE will fault");
#if !AX_ARCH_ENABLE_INTERRUPTS
	ax_log(AX_LOG_INFO, "arch: GDT/IDT/exceptions live; PIC/LAPIC/IOAPIC/IRQ/timer/HPET/T005 "
	       "disabled (AX_ARCH_ENABLE_INTERRUPTS=0)");
#else
	const struct ax_boot_info *bi = ax_boot_info();

	hhdm = bi->hhdm_offset;
	/* T005 memory bring-up, before any MMIO user (LAPIC xAPIC, IOAPIC, HPET). */
	if (ax_mm_early_init && ax_pmm_init && ax_mm_cpu_init && ax_mm_cpu_probe) {
		static struct ax_region regions[AX_MEMMAP_MAX_COPY];
		struct ax_pmm_range early;
		size_t n;

		/* CPU paging features on the BSP first, interrupts still off: PAT, EFER.NXE, CR0.WP.
		 * Later mappings (including ax_mm_early_init's MMIO ones, which only set NX when
		 * EFER.NXE is already on) then see the final state. APs must call ax_mm_cpu_init()
		 * too once SMP exists. -1 = no PAT (only default memory types): warn, carry on. */
		ax_mm_cpu_probe();
		{
			int rc = ax_mm_cpu_init();

			if (rc != 0)   /* -1 no PAT, -2 not probed */
				ax_log(AX_LOG_WARN, "arch: ax_mm_cpu_init rc=%d, UC/WC mappings unavailable", rc);
			if (!ax_mm_cpu_caps()->nx)
				ax_log(AX_LOG_WARN, "arch: CPU has no NX: all mappings are executable");
		}
		/* W06: reads the memmap, ax_memmap_boot, ax_early_alloc_init, ax_mmio_init, HHDM check. */
		if (ax_mm_early_init() != 0)
			ax_panic("arch_init: early memory init failed");
		/* Usable RAM only, normalised. The kernel image is its own memmap type, so no
		 * carve-out (0,0). The reclaimable variant is NOT used until RSDP/memmap use is done. */
		n = ax_memmap_boot(0, 0, regions, AX_MEMMAP_MAX_COPY);
		if (n == (size_t)-1 || n == 0)
			ax_panic("arch_init: no usable memory in the boot memory map");
		/* The whole early pool stays reserved: early pages (MMIO page tables) can still be
		 * handed out after the PMM is up. */
		ax_early_alloc_pool(&early.base, &early.len);
		if (ax_pmm_init(regions, n, ax_boot_info()->hhdm_offset, &early, early.len ? 1 : 0, 0)
		    != AX_PMM_OK)
			ax_panic("arch_init: PMM init failed");
		/* Adopt Limine's tables as the kernel space (BSP, after the PMM); needed by ax_map*. */
		if (ax_paging_init(ax_boot_info()->hhdm_offset) != 0)
			ax_panic("arch_init: paging init failed");
#if AX_ARCH_MM_SELFTEST
		ax_mm_nx_selftest();
#endif
#ifdef AXV_SELFTEST
		{ extern unsigned ax_mm_selftest(void); /* W13 kernel/mm/test_mm.c; W15 hook */ ax_mm_selftest(); }
#endif
		/* heap (W07) is separate; the PMM needs no further call */
	} else {
		ax_log(AX_LOG_WARN, "arch: T005 memory manager not linked, MMIO unavailable");
	}
	/* ACPI is optional: any failure is logged and we carry on with x2APIC/xAPIC + PIT.
	 * With T005 linked, madt_glue maps tables via ax_phys_map_ro (failure = non-fatal).
	 * Without it, never touch the RSDP unless the memmap says the HHDM covers it. */
	if (bi->rsdp_phys == 0 || (!ax_phys_map_ro && !hhdm_covers(bi->rsdp_phys, 36)))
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
#ifdef AXV_SELFTEST
	/* W15: build with -DAXV_SELFTEST=1 to run the T006 AXV-TEST suites (W13) after interrupts are on. */
	ax_arch_selftest();
#endif
#endif /* AX_ARCH_ENABLE_INTERRUPTS */
}
