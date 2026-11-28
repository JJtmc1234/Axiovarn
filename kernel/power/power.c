/* SPDX-License-Identifier: GPL-3.0-only */
/* power.c - ACPI S5 shutdown and system reset (T031 slice A, L01-W02).
 * Every loop is bounded; no step spins forever, and a failed power-off ends in a printed line and hlt. */
#include <ax/types.h>
#include <ax/power.h>
#include <ax/printk.h>
#include "power_hw.h"

#define PM1_SCI_EN     (1u << 0)
#define PM1_SLP_TYP(t) ((u16)(((t) & 7u) << 10))
#define PM1_SLP_TYP_MASK ((u16)(7u << 10))
#define PM1_SLP_EN     ((u16)(1u << 13))

#define SCI_EN_POLLS   3000u      /* polls; each is followed by SCI_EN_STEP delay units (~1 us each): ~3 s, the ACPI limit */
#define SCI_EN_STEP    1000u
#define RESET_DELAY    100000u    /* x pw_delay: ~100 ms for the machine to go away after a reset write */
#define PM_DELAY       100000u
#define KBC_POLLS      10000u

static struct ax_power_hw g_hw;
static bool g_hw_set;

void ax_power_set_hw(const struct ax_power_hw *hw)
{
	if (!hw) {
		g_hw_set = false;
		return;
	}
	g_hw = *hw;
	g_hw_set = true;
	/* Ports are 16 bit. A bad FADT value must not silently alias another port (0x10604 -> 0x0604). */
	if (g_hw.pm1a_cnt > 0xFFFFu || g_hw.pm1b_cnt > 0xFFFFu || g_hw.smi_cmd > 0xFFFFu) {
		printk("ax_power: PM1/SMI port above 0xFFFF (pm1a=0x%x pm1b=0x%x smi=0x%x), ignoring it\n",
		       (unsigned)g_hw.pm1a_cnt, (unsigned)g_hw.pm1b_cnt, (unsigned)g_hw.smi_cmd);
		if (g_hw.pm1a_cnt > 0xFFFFu) g_hw.pm1a_cnt = 0;
		if (g_hw.pm1b_cnt > 0xFFFFu) g_hw.pm1b_cnt = 0;
		if (g_hw.smi_cmd > 0xFFFFu) g_hw.smi_cmd = 0;
	}
}

static void delay_units(u32 n)
{
	while (n--)
		pw_delay();
}

static void halt_forever(void) AX_NORETURN;
static void halt_forever(void)
{
	pw_cli();
	for (;;)
		pw_halt();
}

/* Enable ACPI mode through SMI_CMD if SCI_EN is clear. Idempotent, bounded (~3 s), thread context,
 * needs ax_power_set_hw() first. Returns 0 if SCI_EN is set (or becomes set), -1 otherwise. */
int ax_power_acpi_enable(void)
{
	u32 i;

	if (!g_hw_set || !g_hw.pm1a_cnt)
		return -1;
	if (pw_inw((u16)g_hw.pm1a_cnt) & PM1_SCI_EN)
		return 0;
	if (!g_hw.smi_cmd || !g_hw.acpi_enable)
		return -1;              /* no way to turn it on */
	pw_outb((u16)g_hw.smi_cmd, g_hw.acpi_enable);
	for (i = 0; i < SCI_EN_POLLS; i++) {
		if (pw_inw((u16)g_hw.pm1a_cnt) & PM1_SCI_EN)
			return 0;
		delay_units(SCI_EN_STEP);
	}
	return -1;
}

/* Keep the other PM1 control bits, replace SLP_TYP, optionally set SLP_EN. */
static void pm1_write(u32 port, u8 typ, bool en)
{
	u16 v = pw_inw((u16)port);

	v = (u16)((v & ~(PM1_SLP_TYP_MASK | PM1_SLP_EN)) | PM1_SLP_TYP(typ));
	if (en)
		v |= PM1_SLP_EN;
	pw_outw((u16)port, v);
}

void ax_power_off(void)
{
	if (!g_hw_set) {
		printk("ax_power: power off requested but no ACPI hardware info; halting\n");
		halt_forever();
	}
	if (g_hw.hw_reduced || !g_hw.pm1a_cnt) {
		printk("ax_power: no PM1a control block (hw_reduced=%d); cannot power off, halting\n",
		       g_hw.hw_reduced ? 1 : 0);
		halt_forever();
	}
	if (!g_hw.s5_known)
		printk("ax_power: _S5_ not found, using fallback SLP_TYP %u/%u\n",
		       (unsigned)g_hw.slp_typ_a, (unsigned)g_hw.slp_typ_b);
	if (ax_power_acpi_enable() != 0)
		printk("ax_power: SCI_EN not set after ACPI enable; trying the S5 write anyway\n");

	pw_cli();
	/* Order as in the ACPI sleep sequence: SLP_TYP to a and b first, then SLP_EN to a and b. */
	pm1_write(g_hw.pm1a_cnt, g_hw.slp_typ_a, false);
	if (g_hw.pm1b_cnt)
		pm1_write(g_hw.pm1b_cnt, g_hw.slp_typ_b, false);
	pm1_write(g_hw.pm1a_cnt, g_hw.slp_typ_a, true);
	if (g_hw.pm1b_cnt)
		pm1_write(g_hw.pm1b_cnt, g_hw.slp_typ_b, true);

	delay_units(PM_DELAY);
	printk("ax_power: S5 written to PM1 (a=0x%x b=0x%x) but the machine is still running; halting\n",
	       (unsigned)g_hw.pm1a_cnt, (unsigned)g_hw.pm1b_cnt);
	halt_forever();
}

static void reset_via_acpi(void)
{
	if (!g_hw_set || !g_hw.reset_sup)
		return;
	switch (g_hw.reset_space) {
	case 1:
		if (g_hw.reset_addr > 0xFFFFu)
			return;
		pw_outb((u16)g_hw.reset_addr, g_hw.reset_value);
		break;
	case 0:
		pw_mmio_write8(g_hw.reset_addr, g_hw.reset_value);
		break;
	default:                        /* PCI config space: not supported here, fall through to 0xCF9 */
		printk("ax_power: RESET_REG in space %u not supported, trying 0xCF9\n", (unsigned)g_hw.reset_space);
		return;
	}
	delay_units(RESET_DELAY);
}

static void reset_via_cf9(void)
{
	u8 v = (u8)(pw_inb(0xCF9) & ~0x04u);   /* keep other bits, clear RST_CPU */

	pw_outb(0xCF9, (u8)(v | 0x02u));        /* SYS_RST, no RST_CPU yet */
	delay_units(50);
	pw_outb(0xCF9, (u8)(v | 0x0Eu));        /* RST_CPU | SYS_RST | FULL_RST */
	delay_units(RESET_DELAY);
}

static void reset_via_kbc(void)
{
	u32 i;

	for (i = 0; i < KBC_POLLS; i++) {       /* wait for the input buffer to drain, bounded */
		if (!(pw_inb(0x64) & 0x02))
			break;
		pw_delay();
	}
	pw_outb(0x64, 0xFE);                    /* pulse the CPU reset line */
	delay_units(RESET_DELAY);
}

void ax_power_reboot(void)
{
	pw_cli();
	reset_via_acpi();
	reset_via_cf9();
	reset_via_kbc();
	printk("ax_power: reset methods did not reset the machine, forcing a triple fault\n");
	pw_triple_fault();
	halt_forever();                         /* only reached if the triple fault returned */
}
