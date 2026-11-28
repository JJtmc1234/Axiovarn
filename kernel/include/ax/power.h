/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/power.h - ACPI shutdown and reboot (T031 slice A, L01-W02).
 *
 * The FADT/_S5_ parser (L01-W01) fills struct ax_power_hw and calls ax_power_set_hw().
 * Without hardware info ax_power_off() cannot work (it prints one line and halts), but
 * ax_power_reboot() still tries port 0xCF9, the 8042 and a triple fault. */
#ifndef AX_POWER_H
#define AX_POWER_H

#include <ax/types.h>

struct ax_power_hw {
	u32  smi_cmd;                /* I/O port, 0 = no SMI command port (ACPI already enabled) */
	u8   acpi_enable, acpi_disable;
	u32  pm1a_cnt, pm1b_cnt;     /* I/O port numbers of PM1x_CNT_BLK, 0 = absent */
	u8   slp_typ_a, slp_typ_b;   /* SLP_TYP values from _S5_ (0..7) */
	bool s5_known;               /* false: _S5_ not found, slp_typ_* hold the documented fallback */
	bool hw_reduced;             /* FADT HW_REDUCED_ACPI: no PM1 fixed hardware, S5 write is not possible */
	bool reset_sup;              /* FADT RESET_REG_SUP */
	u8   reset_space;            /* RESET_REG address space: 0 memory, 1 I/O, 2 PCI config */
	u64  reset_addr;
	u8   reset_value;
};

/* Copy of the structure is kept. Pass NULL to forget it. */
void ax_power_set_hw(const struct ax_power_hw *hw);

/* Enable ACPI mode (SMI_CMD <- ACPI_ENABLE) if SCI_EN is clear. The ONE implementation: the power button
 * code calls this too. Idempotent, bounded (~3 s), 0 if SCI_EN is/gets set, -1 otherwise (or no hw info). */
int ax_power_acpi_enable(void);

/* Load the FADT and _S5_ (acpi_fadt.h) and call ax_power_set_hw(). 0 or a negative AX_FADT_E_*; on failure
 * reboot still works, shutdown prints a line and halts. Call once after the ACPI finder is usable. */
int ax_power_init(void);

/* S5: enable ACPI mode if needed, write SLP_TYP|SLP_EN to PM1a (and b). If the machine is
 * still running afterwards, print one line and halt (hlt with interrupts off, never a silent spin). */
void ax_power_off(void) AX_NORETURN;

/* Reset: ACPI RESET_REG if RESET_REG_SUP, then 0xCF9, then the 8042, then a triple fault. */
void ax_power_reboot(void) AX_NORETURN;

/* QEMU self-test (kernel/power/power_selftest.c): exists only in builds with -DAX_BOOT_TEST and
 * -DAX_POWER_SELFTEST_MODE=shutdown|reboot|reboot_counter. Call after ax_power_init(). Never returns. */
#if defined(AX_BOOT_TEST) && defined(AX_POWER_SELFTEST_MODE)
void ax_power_selftest(void) AX_NORETURN;
#endif

#endif
