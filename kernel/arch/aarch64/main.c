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

#if defined(AX_A64_CASE_FAULT)
#define CASE "aarch64-fault"
#define PASSNAME "aarch64-fault.fault-banner"
#elif defined(AX_A64_CASE_EL2)
#define CASE "aarch64-el2-drop"
#define PASSNAME "aarch64-el2-drop.uart-from-dtb"
#else
#define CASE "aarch64-boot"
#define PASSNAME "aarch64.uart-from-dtb"
#endif

#define PSCI_SYSTEM_OFF 0x84000008u
#define DTB_MAX_LEN     (2u * 1024u * 1024u)

static uint64_t entry_el_saved;
#ifdef AX_A64_CASE_FAULT
static uint64_t uart_base_saved;
static uint64_t fault_site;     /* address of the instruction that must fault */
#define FAULT_EC 0x3c          /* BRK instruction execution in AArch64 */
#endif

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

static const char *const vec_name[16] = {
	"sync_cur_sp0", "irq_cur_sp0", "fiq_cur_sp0", "serror_cur_sp0",
	"sync_cur_spx", "irq_cur_spx", "fiq_cur_spx", "serror_cur_spx",
	"sync_lower_a64", "irq_lower_a64", "fiq_lower_a64", "serror_lower_a64",
	"sync_lower_a32", "irq_lower_a32", "fiq_lower_a32", "serror_lower_a32"
};

/* Every exception vector ends here. Prints the fault banner on the DTB-derived PL011, then
 * PSCI SYSTEM_OFF. In the fault case (AX_A64_CASE_FAULT) the exception is judged: vector
 * sync_cur_spx, expected EC and ELR == the fault site, so the PASS line is only printed for the
 * fault the test asked for. Anywhere else it is a FAIL. */
void a64_exception(uint64_t idx, uint64_t esr, uint64_t elr, uint64_t far)
{
	printk("AXV-FAULT vec=%s esr=0x%016llx elr=0x%016llx far=0x%016llx\n",
	       vec_name[idx & 15], (unsigned long long)esr, (unsigned long long)elr,
	       (unsigned long long)far);
#ifdef AX_A64_CASE_FAULT
	if (idx == 4 && ((esr >> 26) & 0x3f) == FAULT_EC && elr == fault_site) {
		printk("AXV-TEST PASS " PASSNAME " base=0x%016llx\n", (unsigned long long)uart_base_saved);
		printk("AXV-TEST END " CASE "\n");
		a64_poweroff();
	}
#endif
	printk("AXV-TEST FAIL " CASE ".unexpected-exception vec=%llu\n", (unsigned long long)idx);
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
#ifdef AX_A64_CASE_FAULT
	uart_base_saved = base;
#endif

	printk("AXV-TEST BEGIN " CASE "\n");
#ifdef AX_A64_TEST_HANG
	for (;;)
		__asm__ volatile("wfe");
#endif
	printk("AXV-TEST INFO " CASE ".el entry=%llu now=%llu\n",
	       (unsigned long long)entry_el, (unsigned long long)current_el());
#if defined(AX_A64_CASE_FAULT)
	/* Fault case: the only PASS line is printed by a64_exception, after a real fault. With the
	 * trigger off no fault happens, so we reach END without a PASS (negative control). */
	fault_site = (uint64_t)(uintptr_t)a64_fault_brk;
#ifdef AX_A64_TEST_FAULT
	a64_fault_brk();   /* takes one fault; the handler prints the banner and powers off */
#endif
#else
#ifdef AX_A64_CASE_EL2
	if (!(entry_el == 2 && current_el() == 1))
		printk("AXV-TEST FAIL " CASE ".el-drop\n");
	else
#endif
#ifndef AX_A64_TEST_NO_BANNER
		printk("AXV-TEST PASS " PASSNAME " base=0x%016llx\n", (unsigned long long)base);
#endif
	;
#endif
	printk("AXV-TEST END " CASE "\n");
	a64_poweroff();
}
