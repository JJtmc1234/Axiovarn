/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Spike (T013 phase 2B): can an AArch64 `virt` guest make QEMU exit nonzero?
 * Linked with kernel/arch/aarch64/{start.S,linker.ld,fdt.c,pci_ecam.c}. Console base comes from the
 * DTB (fdt.c). The ECAM base and the 32-bit MMIO window below are the values QEMU 11.1.2 `virt` puts in
 * the DTB node `pcie@10000000` (compatible pci-host-ecam-generic): reg 0x4010000000, ranges 32-bit MMIO
 * 0x10000000 size 0x2eff0000. A real driver must read them from that node; this spike does not.
 * PROBE_MODE: 1 = pvpanic PANICKED event, 2 = PSCI SYSTEM_OFF, 3 = PSCI SYSTEM_RESET, 4 = spin.
 */
#include <stdint.h>
#include "a64.h"
#include "fdt.h"
#include "pci_ecam.h"

#ifndef PROBE_MODE
#define PROBE_MODE 1
#endif
#define ECAM_BASE   0x4010000000ull
#define MMIO_BASE   0x10000000ull
#define MMIO_SIZE   0x2eff0000ull
#define PVPANIC_VEN 0x1b36
#define PVPANIC_DEV 0x0011
#define PVPANIC_PANICKED 1u

static volatile uint8_t *uart;

static void putc_(char c)
{
	while (*(volatile uint32_t *)(uart + 0x18) & (1u << 5))
		;
	*(volatile uint32_t *)uart = (uint8_t)c;
}
static void puts_(const char *s) { while (*s) putc_(*s++); }
static void hex(uint64_t v)
{
	puts_("0x");
	for (int i = 60; i >= 0; i -= 4)
		putc_("0123456789abcdef"[(v >> i) & 15]);
}
static void psci(uint32_t fn)
{
	register uint64_t x0 __asm__("x0") = fn;
	__asm__ volatile("hvc #0" : "+r"(x0) : : "memory");
}
static uint32_t cfg_rd(void *c, uint32_t off) { (void)c; return *(volatile uint32_t *)(ECAM_BASE + off); }
static void cfg_wr(void *c, uint32_t off, uint32_t v) { (void)c; *(volatile uint32_t *)(ECAM_BASE + off) = v; }

void a64_poweroff(void) { psci(0x84000008u); for (;;) __asm__ volatile("wfe"); }
void a64_fatal(uint64_t esr, uint64_t elr, uint64_t far)
{
	puts_("probe: EXCEPTION esr="); hex(esr); puts_(" elr="); hex(elr); puts_(" far="); hex(far); puts_("\n");
	a64_poweroff();
}

void arch_a64_main(const void *dtb, uint64_t entry_el)
{
	uint64_t base = 0, size = 0, bar, bsz;
	struct pci_cfg_ops ops = { cfg_rd, cfg_wr, 0 };
	int64_t cfg;
	int rc;

	(void)entry_el; (void)ops;
	if (ax_fdt_stdout_reg(dtb, 2u * 1024 * 1024, &base, &size) != AX_FDT_OK)
		a64_poweroff();
	uart = (volatile uint8_t *)(uintptr_t)base;
	puts_("probe: begin mode="); hex(PROBE_MODE); puts_("\n");
#if PROBE_MODE == 1
	cfg = pci_find(&ops, PVPANIC_VEN, PVPANIC_DEV);
	puts_("probe: pci_find="); hex((uint64_t)cfg); puts_("\n");
	if (cfg < 0)
		a64_poweroff();
	rc = pci_bar0_assign(&ops, (uint32_t)cfg, MMIO_BASE, MMIO_SIZE, &bar, &bsz);
	puts_("probe: bar0 rc="); hex((uint64_t)(int64_t)rc); puts_(" addr="); hex(bar); puts_(" size="); hex(bsz); puts_("\n");
	if (rc)
		a64_poweroff();
	puts_("probe: writing PVPANIC_PANICKED\n");
	*(volatile uint8_t *)(uintptr_t)bar = PVPANIC_PANICKED;
	puts_("probe: still running after panic write\n");
#elif PROBE_MODE == 2
	(void)cfg; (void)rc; (void)bar; (void)bsz;
	puts_("probe: PSCI SYSTEM_OFF\n"); psci(0x84000008u);
#elif PROBE_MODE == 3
	(void)cfg; (void)rc; (void)bar; (void)bsz;
	puts_("probe: PSCI SYSTEM_RESET\n"); psci(0x84000009u);
#else
	(void)cfg; (void)rc; (void)bar; (void)bsz;
#endif
	puts_("probe: spinning\n");
	for (;;)
		__asm__ volatile("wfe");
}
