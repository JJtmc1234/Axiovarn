/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * AArch64 bring-up proof (T041): read the console address from the DTB (x0),
 * print an AXV-TEST banner through the shared printk, power off via PSCI.
 * Claim: "boots to a DTB-derived banner under TCG" and nothing more.
 *
 * Test knobs (build-time, used only by tests/aarch64/run.sh negative controls):
 *   AX_A64_TEST_NO_BANNER  skip the PASS line          (N2)
 *   AX_A64_TEST_HANG       spin after BEGIN, no exit    (N3)
 *   AX_A64_CASE_EL2        case aarch64-el2-drop: PASS only if entered at EL2 and now at EL1
 */
#include <stddef.h>
#include <stdint.h>
#include <ax/printk.h>
#include "a64.h"
#include "fdt.h"

#ifdef AX_A64_CASE_EL2
#define CASE "aarch64-el2-drop"
#define PASSNAME "aarch64-el2-drop.uart-from-dtb"
#else
#define CASE "aarch64-boot"
#define PASSNAME "aarch64.uart-from-dtb"
#endif

#define PSCI_SYSTEM_OFF 0x84000008u
#define DTB_MAX_LEN     (2u * 1024u * 1024u)

static uint64_t entry_el_saved;

static uint64_t current_el(void)
{
	uint64_t v;
	__asm__ volatile("mrs %0, CurrentEL" : "=r"(v));
	return v >> 2;
}

/* PSCI conduit: hvc when entered at EL1, smc when the kernel was entered at EL2
 * (QEMU virt with virtualization=on uses smc). W07 observed both give rc 0. */
void a64_poweroff(void)
{
	register uint64_t x0 __asm__("x0") = PSCI_SYSTEM_OFF;
	if (entry_el_saved == 2)
		__asm__ volatile("smc #0" : "+r"(x0) : : "memory");
	else
		__asm__ volatile("hvc #0" : "+r"(x0) : : "memory");
	for (;;)
		__asm__ volatile("wfe");
}

void a64_fatal(uint64_t esr, uint64_t elr, uint64_t far)
{
	printk("AXV-TEST FAIL " CASE ".unexpected-exception esr=0x%016llx elr=0x%016llx far=0x%016llx\n",
	       (unsigned long long)esr, (unsigned long long)elr, (unsigned long long)far);
	a64_poweroff();
}

void arch_a64_main(const void *dtb, uint64_t entry_el)
{
	size_t total = 0;
	uint64_t base = 0, size = 0;
	int rc;

	entry_el_saved = entry_el;

	/* No console until the DTB names one: a failure here is silent, and the
	 * test reports it as a missing banner. */
	if (!dtb || ax_fdt_totalsize(dtb, 64, &total) != AX_FDT_OK || total > DTB_MAX_LEN)
		a64_poweroff();
	rc = ax_fdt_stdout_reg(dtb, total, &base, &size);
	if (rc != AX_FDT_OK)
		a64_poweroff();
	a64_uart_set_base(base);

	printk("AXV-TEST BEGIN " CASE "\n");
#ifdef AX_A64_TEST_HANG
	for (;;)
		__asm__ volatile("wfe");
#endif
	printk("AXV-TEST INFO " CASE ".el entry=%llu now=%llu\n",
	       (unsigned long long)entry_el, (unsigned long long)current_el());
#ifdef AX_A64_CASE_EL2
	if (!(entry_el == 2 && current_el() == 1))
		printk("AXV-TEST FAIL " CASE ".el-drop\n");
	else
#endif
#ifndef AX_A64_TEST_NO_BANNER
		printk("AXV-TEST PASS " PASSNAME " base=0x%016llx\n", (unsigned long long)base);
#endif
	printk("AXV-TEST END " CASE "\n");
	a64_poweroff();
}
