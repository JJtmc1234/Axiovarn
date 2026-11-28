/* SPDX-License-Identifier: MIT */
/* kmain for the ring 3 dispatcher selftest. Replaces kernel/core/main.c in the overlay build. */
#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/gdt.h>
void ax_syscall_ring3_selftest(void);
void kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted\n");
	ax_gdt_init();
	ax_syscall_ring3_selftest();
	for (;;) __asm__ volatile("hlt");
}
