// SPDX-License-Identifier: GPL-3.0-only
/* kernel/drivers/rtc/rtc_qemu_probe.c - T024 QEMU boot probe (L01-W09).
 *
 * Reads the REAL CMOS RTC of a QEMU guest through ax_rtc_read()/ax_rtc_read_unix() and prints
 * exactly one parseable line:
 *     rtc: unix=<N> date=YYYY-MM-DD hh:mm:ss rc=<ax_rtc_read result>
 * The host script tests/boot/rtc-q35-run.sh compares N with the expected unix time of the
 * `-rtc base=...,clock=vm` value. This file makes NO pass/fail decision: the guest cannot
 * know what base QEMU was given. Not called from kmain; the integration glue is a local,
 * uncommitted kmain patch under AX_BOOT_TEST (call ax_rtc_qemu_probe() then ax_debug_exit).
 */
#include <ax/types.h>
#include <ax/printk.h>
#include <ax/rtc.h>
#include <ax/cpu.h>

void ax_rtc_qemu_probe(void);

void ax_rtc_qemu_probe(void)
{
	struct ax_rtc_time t = {0};
	int rc = ax_rtc_read(&t);
	u64 unix_s = ax_rtc_read_unix();

	/* Raw CMOS registers, read directly (diagnostic only; the driver's decode is judged by the unix line). */
	{
		static const u8 idx[] = { 0x00, 0x02, 0x04, 0x07, 0x08, 0x09, 0x32, 0x0b, 0x0d };
		u8 v[9];
		int i;

		for (i = 0; i < 9; i++) {
			ax_outb(0x70, idx[i]);
			v[i] = ax_inb(0x71);
		}
		printk("rtc-raw: sec=%02x min=%02x hour=%02x day=%02x mon=%02x year=%02x century=%02x statb=%02x statd=%02x\n",
		       v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]);
	}
	printk("rtc: unix=%llu date=%04u-%02u-%02u %02u:%02u:%02u rc=%d\n",
	       (unsigned long long)unix_s, (unsigned)t.year, (unsigned)t.month,
	       (unsigned)t.day, (unsigned)t.hour, (unsigned)t.minute, (unsigned)t.second, rc);
}
