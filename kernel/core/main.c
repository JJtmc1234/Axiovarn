/* SPDX-License-Identifier: GPL-3.0-only */
#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/bootcheck.h>
#include <ax/arch.h>

void kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted\n");
	arch_init();
	bootcheck_run();
	bootcheck_finish();
	for (;;)
		__asm__ volatile("hlt");
}
