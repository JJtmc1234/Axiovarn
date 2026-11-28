/* SPDX-License-Identifier: GPL-3.0-only */
/* power_selftest.c - QEMU self-test for ACPI shutdown and reboot (T031 slice A, L01-W02).
 *
 * Compiled only with -DAX_BOOT_TEST and -DAX_POWER_SELFTEST_MODE=<mode>, mode one of
 *   shutdown        boot counter line, "shutdown requested", ax_power_off()
 *   reboot          boot 1: counter, "reboot requested", ax_power_reboot(); a 2nd boot (counter > 1) shuts down
 *   reboot_counter  same code path as reboot; the runner's mode reboot-counter passes `-action reboot=reset`
 *                   so QEMU really boots a second time (spelled with an underscore: a macro value cannot hold '-')
 * Contract: tests/boot/power-q35-run.sh (L01-W09). Lines on the console, no AXV-TEST markers, the verdict is the
 * runner's (QEMU exit status and the lines below):
 *   power: boot counter N                 every boot; N = byte in CMOS NVRAM index 0x40, which survives a system reset
 *   power: shutdown requested             right before ax_power_off()
 *   power: reboot requested               right before ax_power_reboot()
 *   power: second boot seen, shutting down   counter > 1 in a reboot mode, then ax_power_off()
 * ax_power_off()/ax_power_reboot() never return, so the runner's "power: ... did not ..." lines cannot be printed
 * from here; a power action that has no effect ends in power.c's own "still running; halting" line and the runner's
 * QEMU timeout. The self-test never panics.
 *
 * Caller (kmain wiring is L06's; W09 uses a local patch): after ax_mm_early_init() and ax_power_init(), call
 * ax_power_selftest(). Without a successful ax_power_init() shutdown halts with a line and reboot uses 0xCF9. */
#if defined(AX_BOOT_TEST) && defined(AX_POWER_SELFTEST_MODE)
#include <ax/types.h>
#include <ax/power.h>
#include <ax/printk.h>
#include "power_hw.h"

#define PS_MODE_shutdown       1
#define PS_MODE_reboot         2
#define PS_MODE_reboot_counter 2
#define PS_CAT2(a, b) a##b
#define PS_CAT(a, b)  PS_CAT2(a, b)
#define PS_MODE PS_CAT(PS_MODE_, AX_POWER_SELFTEST_MODE)

#define CMOS_INDEX_PORT 0x70
#define CMOS_DATA_PORT  0x71
#define CMOS_BOOT_COUNTER 0x40   /* NVRAM byte above the RTC/BIOS registers; bit 7 of the index (NMI) stays 0 */

static u8 cmos_read(u8 idx)
{
	pw_outb(CMOS_INDEX_PORT, idx);
	return pw_inb(CMOS_DATA_PORT);
}

static void cmos_write(u8 idx, u8 v)
{
	pw_outb(CMOS_INDEX_PORT, idx);
	pw_outb(CMOS_DATA_PORT, v);
}

void ax_power_selftest(void)
{
	u8 n = (u8)(cmos_read(CMOS_BOOT_COUNTER) + 1u);   /* wraps at 256: only "larger than before" matters within a run */

	if (n == 0)
		n = 1;
	cmos_write(CMOS_BOOT_COUNTER, n);
	printk("power: boot counter %u\n", (unsigned)n);
#if PS_MODE == 1
	printk("power: shutdown requested\n");
	ax_power_off();
#else
	if (n > 1) {
		printk("power: second boot seen, shutting down\n");
		ax_power_off();
	}
	printk("power: reboot requested\n");
	ax_power_reboot();
#endif
}
#endif
