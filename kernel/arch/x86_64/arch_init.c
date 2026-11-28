/* SPDX-License-Identifier: GPL-3.0-only */
/* arch_init - x86-64 early CPU, memory, interrupt and timer bring-up. Owner: L04-W14.
 * Order is fixed by agents/L04/PLAN-T006.md. Glue only; drivers live in sibling files. */
#include <stddef.h>

/* Gating (L04/Archie). Always on: GDT, IDT, exceptions, FPU/SSE.
 *  AX_ARCH_ENABLE_MM   (default 1): memory bring-up (T005): CPU paging features, early allocator,
 *                      MMIO mapper, PMM, paging. Needed by every user of ax_mmio_map (PCI/ECAM).
 *  AX_ARCH_ENABLE_INTERRUPTS (default 0): T006 hardware not yet run on real QEMU: ACPI MADT, PIC,
 *                      LAPIC, IOAPIC, IRQ dispatch, timer, sti. Needs the MM (ACPI tables and
 *                      IOAPIC/xAPIC registers are mapped through ax_phys_map_ro / ax_mmio_map):
 *                      with MM off it logs one error and skips the hardware instead of faulting.
 * Override with -DAX_ARCH_ENABLE_MM=0/1 and -DAX_ARCH_ENABLE_INTERRUPTS=0/1 (AX_CONFIG_CFLAGS). */
#ifndef AX_ARCH_ENABLE_MM
#define AX_ARCH_ENABLE_MM 1
#endif
#ifndef AX_ARCH_ENABLE_INTERRUPTS
#define AX_ARCH_ENABLE_INTERRUPTS 0
#endif
#ifndef AX_ARCH_MM_FATAL
#define AX_ARCH_MM_FATAL 0      /* 1: a failing mm step panics (test/full-flag builds); 0: log, mm stays not ready, boot continues */
#endif
#ifndef AX_DMA_SELFTEST
#define AX_DMA_SELFTEST 0       /* 1: run the T023 DMA selftests (suites dma, dma-timing) at boot; needs MM (and IRQ for timing) on */
#endif
#ifndef AX_ARCH_MM_SELFTEST
#define AX_ARCH_MM_SELFTEST 0   /* 1: run the mm_nx AXV-TEST suite at boot (needs MM on) */
#endif

#include <stdint.h>
#include <ax/arch.h>
#include <ax/cpu.h>
#include <ax/cpu_fpu.h>    /* W05: ax_cpu_fpu_init (SSE for ring 3) */
#include "arch_internal.h"
#if AX_DMA_SELFTEST
#include <ax/dma_selftest.h>   /* L11-W10 T023: dma_selftest_mm, dma_selftest_timing */
#endif

#if AX_ARCH_ENABLE_MM || AX_ARCH_ENABLE_INTERRUPTS
#include <ax/boot.h>
#endif
#if AX_ARCH_ENABLE_MM
#include <ax/early_alloc.h>  /* W06 T005: ax_early_alloc_pool */
#include <ax/mm.h>           /* W06 T005: ax_mm_early_init */
#include <ax/mm_cpu.h>       /* W05 T005: ax_mm_cpu_probe/init (PAT, EFER.NXE, CR0.WP) */
#include <ax/paging.h>       /* W06/W02: ax_paging_init */
#include <ax/hhdm_nx.h>      /* T034 F1: ax_hhdm_enforce_nx */
#include <ax/hhdm_ro.h>      /* T034 F2: ax_hhdm_protect_image */
#include <ax/mm_nx_test.h>   /* W14: ax_mm_nx_selftest */
#include <ax/memmap.h>       /* W11: ax_memmap_boot, struct ax_region */
#include <ax/mmio.h>         /* W06 T005 */
#include <ax/pmm.h>          /* W04: ax_pmm_init */
#endif
#if AX_ARCH_ENABLE_INTERRUPTS
#include <ax/irq.h>
#include <ax/lapic_timer.h>
#include <ax/refclk.h>
#include <ax/time.h>
#include "madt_glue.h"   /* W06: ax_acpi_madt_init, ax_acpi_apply_nmi */
#include "lapic.h"       /* W05 (arch-private) */
#include <ax/ipi.h>      /* W05 T034 */
#include "pic.h"         /* W04 */
#ifdef AXV_SELFTEST
#include "test_axv.h"    /* W13: ax_arch_selftest */
#endif
#endif

/* TEMPORARY: not a mapper. T005's kernel/mm/mmio.c provides the real ax_mmio_map and its
 * strong definition overrides this one. Always compiled so lapic.c/ioapic.c link even when the
 * mm is not part of the tree; it returns NULL, so IOAPIC/xAPIC init fail cleanly. */
__attribute__((weak)) void *ax_mmio_map(uint64_t phys, size_t len)
{ (void)phys; (void)len; return NULL; }

#if AX_ARCH_ENABLE_MM
/* T005 symbols (W06/W04/W05, kernel/mm/): weak references so a tree without kernel/mm still
 * links; if any is absent the mm bring-up is skipped with a log line and mm_ready stays 0. */
extern __typeof__(ax_mm_early_init) ax_mm_early_init __attribute__((weak));
extern __typeof__(ax_mm_cpu_init) ax_mm_cpu_init __attribute__((weak));
extern __typeof__(ax_mm_cpu_probe) ax_mm_cpu_probe __attribute__((weak));
extern __typeof__(ax_pmm_init) ax_pmm_init __attribute__((weak));

/* A failing step: log it with its return code, then panic (AX_ARCH_MM_FATAL=1) or give up on the
 * mm and let the boot continue without it. */
#define MM_FAIL(step, rc) do { \
		ax_log(AX_LOG_ERR, "arch: mm bring-up failed in %s (rc=%d)%s", step, (int)(rc), \
		       AX_ARCH_MM_FATAL ? "" : "; continuing without the memory manager"); \
		if (AX_ARCH_MM_FATAL) \
			ax_panic("arch_init: memory bring-up failed"); \
		return 0; \
	} while (0)

/* 1 once the PMM, MMIO mapper and paging are up; 0 if the mm is not linked or a step failed
 * (logged; panics instead when AX_ARCH_MM_FATAL=1). */
static int arch_mm_init(void)
{
	static struct ax_region regions[AX_MEMMAP_MAX_COPY];
	struct ax_pmm_range early;
	uint64_t hhdm = ax_boot_info()->hhdm_offset;
	size_t n;
	int rc;

	if (!(ax_mm_early_init && ax_pmm_init && ax_mm_cpu_init && ax_mm_cpu_probe)) {
		ax_log(AX_LOG_WARN, "arch: memory manager not linked, MMIO unavailable");
		return 0;
	}
	/* CPU paging features on the BSP first, interrupts still off: PAT, EFER.NXE, CR0.WP. Later
	 * mappings (also ax_mm_early_init's MMIO ones, which set NX only when EFER.NXE is already on)
	 * then see the final state. APs must call ax_mm_cpu_init() too once SMP exists. */
	ax_mm_cpu_probe();
	rc = ax_mm_cpu_init();
	if (rc != 0)   /* -1 no PAT, -2 not probed */
		ax_log(AX_LOG_WARN, "arch: ax_mm_cpu_init rc=%d, UC/WC mappings unavailable", rc);
	if (!ax_mm_cpu_caps()->nx)
		ax_log(AX_LOG_WARN, "arch: CPU has no NX: all mappings are executable");
	/* W06: reads the memmap, ax_early_alloc_init, ax_mmio_init, HHDM layout check; logs
	 * "mm: early init ok ...". */
	rc = ax_mm_early_init();
	if (rc != 0)
		MM_FAIL("ax_mm_early_init", rc);
	/* Usable RAM only, normalised. The kernel image is its own memmap type, so no carve-out (0,0).
	 * The reclaimable variant is NOT used until RSDP/memmap use is finished. */
	n = ax_memmap_boot(0, 0, regions, AX_MEMMAP_MAX_COPY);
	if (n == (size_t)-1 || n == 0)
		MM_FAIL("ax_memmap_boot (no usable memory)", n == 0 ? 0 : -1);
	/* The whole early pool stays reserved: early pages (MMIO page tables) are still handed out
	 * after the PMM is up. */
	ax_early_alloc_pool(&early.base, &early.len);
	rc = ax_pmm_init(regions, n, hhdm, &early, early.len ? 1 : 0, 0);
	if (rc != AX_PMM_OK)
		MM_FAIL("ax_pmm_init", rc);
	/* Adopt Limine's tables as the kernel space (BSP, after the PMM); needed by ax_map*. */
	rc = ax_paging_init(hhdm);
	if (rc != 0)
		MM_FAIL("ax_paging_init", rc);
	/* T034 F1: Limine maps the whole HHDM read/write/execute; data frames never need X through it.
	 * MUST run on the BSP before any AP is started: there is no TLB shootdown, so other CPUs would
	 * keep executable translations. UNTESTED: 1 GiB leaves and RAM above 256 MiB (QEMU only had
	 * 2 MiB and 4 KiB leaves), and real hardware. */
	{
		uint64_t had_nx = 0;
		int64_t n = ax_hhdm_enforce_nx(hhdm, &had_nx);
		if (n < 0)
			ax_log(AX_LOG_WARN, "arch: HHDM left executable (EFER.NXE is off)");
		else
			ax_log(AX_LOG_INFO, "arch: HHDM made non-executable (%lld leaves changed, %llu already NX)",
			       (long long)n, (unsigned long long)had_nx);
	}
	/* T034 F2: the HHDM alias of the kernel text/rodata frames must not be writable. Runs AFTER F1 (above):
	 * splitting a 2 MiB / 1 GiB leaf copies its attributes, so the NX bit F1 set is carried over unchanged.
	 * BSP only, before any AP starts (no TLB shootdown). UNTESTED: 1 GiB leaves, RAM above 256 MiB, real hardware. */
	{
		uint64_t splits = 0;
		int64_t n = ax_hhdm_protect_image(hhdm, &splits);
		if (n < 0)
			ax_log(AX_LOG_WARN, "arch: HHDM alias of the kernel image left writable (rc=%lld)", (long long)n);
		else
			ax_log(AX_LOG_INFO, "arch: HHDM alias of kernel text/rodata made read-only (%lld pages, %llu table splits)",
			       (long long)n, (unsigned long long)splits);
	}
#if AX_ARCH_MM_SELFTEST
	ax_mm_nx_selftest();
#endif
#ifdef AXV_SELFTEST
	{ extern unsigned ax_mm_selftest(void); /* W13 kernel/mm/test_mm.c; W15 hook */ ax_mm_selftest(); }
#endif
#if AX_DMA_SELFTEST
	dma_selftest_mm();   /* T023: needs PMM and paging only, no clock or interrupts */
#endif
	/* heap (W07) is separate; the PMM needs no further call */
	return 1;
}
#endif /* AX_ARCH_ENABLE_MM */

#if AX_ARCH_ENABLE_INTERRUPTS
/* LAPIC spurious vector 0xFF: count it, never EOI (W05, lapic_spurious_note). */
static void lapic_spurious_irq(struct ax_regs *r, void *arg)
{
	(void)r; (void)arg;
	lapic_spurious_note();
}

/* T006 hardware bring-up. Needs the mm (ACPI tables via ax_phys_map_ro, IOAPIC/xAPIC via
 * ax_mmio_map). */
static void arch_irq_init(void)
{
	uint64_t hhdm = ax_boot_info()->hhdm_offset;

	/* ACPI is optional: the finder (kernel/acpi) validates the RSDP and every table and picks a
	 * mapper that is safe for it; any failure is logged and we continue without MADT/IOAPIC. */
	if (ax_acpi_madt_init(ax_boot_info()->rsdp_phys, hhdm) != 0)
		ax_log(AX_LOG_WARN, "arch: no usable MADT/IOAPIC, skipping");
	ax_pic_disable();
	ax_lapic_init(hhdm);
	ax_acpi_apply_nmi();   /* LINT0/1 NMI from the MADT, BSP */
	/* Without a working ax_mmio_map() ax_ioapic_init() must fail, not fault: LAPIC timer and
	 * exceptions still work, only external device IRQs (ISA/IOAPIC) are unavailable. */
	if (ax_ioapic_init(hhdm) != 0)
		ax_log(AX_LOG_WARN, "arch: IOAPIC unavailable, external IRQs disabled");
	ax_irq_init();
	/* 8259 spurious vectors: handler must not EOI (W04). */
	ax_irq_register_noeoi(39, ax_pic_spurious_irq, 0);
	ax_irq_register_noeoi(47, ax_pic_spurious_irq, 0);
	ax_irq_register_noeoi(0xFF, lapic_spurious_irq, 0);   /* LAPIC spurious: no EOI */
	if (ax_ipi_init() != 0)   /* T034: reserve the IPI vectors 0xF0..0xF3; silent on success */
		ax_log(AX_LOG_WARN, "arch: IPI vectors unavailable");
	/* TODO(HPET): not wired. HPET is MMIO (needs ax_mmio_map) and needs an ACPI table lookup.
	 * ax_hpet_init() must NOT be called until then; the PIT is the reference clock. */
	if (ax_clock_init() != 0)
		ax_panic("arch_init: TSC calibration failed");
	ax_timer_init();   /* W11: starts the LAPIC timer via ax_lapic_timer_init() */
	ax_log(AX_LOG_INFO, "arch: init done, enabling interrupts");
	ax_sti();
#if AX_DMA_SELFTEST
	dma_selftest_timing();   /* T023: needs ax_clock_init */
#endif
#ifdef AXV_SELFTEST
	/* W15: build with -DAXV_SELFTEST=1 to run the T006 AXV-TEST suites (W13) after interrupts are on. */
	ax_arch_selftest();
#endif
}
#endif /* AX_ARCH_ENABLE_INTERRUPTS */

static int mm_ready;

int ax_mm_is_ready(void) { return mm_ready; }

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
#if AX_ARCH_ENABLE_MM
	mm_ready = arch_mm_init();
#endif
#if AX_ARCH_ENABLE_INTERRUPTS
	if (mm_ready) {
		arch_irq_init();
		return;
	}
	ax_log(AX_LOG_ERR, "arch: AX_ARCH_ENABLE_INTERRUPTS=1 needs the memory manager (%s); "
	       "ACPI/LAPIC/IOAPIC/timer skipped",
	       AX_ARCH_ENABLE_MM ? "not linked or failed, see above" : "AX_ARCH_ENABLE_MM=0");
#endif
	ax_log(AX_LOG_INFO, "arch: GDT/IDT/exceptions/FPU live, mm %s; PIC/LAPIC/IOAPIC/IRQ/timer/HPET "
	       "disabled (AX_ARCH_ENABLE_INTERRUPTS=%d)", mm_ready ? "up" : "not ready",
	       AX_ARCH_ENABLE_INTERRUPTS);
}
