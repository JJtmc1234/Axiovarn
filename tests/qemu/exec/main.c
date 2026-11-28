/* SPDX-License-Identifier: MIT */
/* kmain for the ELF loader QEMU test (T008, L05-W13). run.sh copies this over kernel/core/main.c in its
 * archive of THIS checkout (never into the repo's kernel/). arch_init() brings up GDT/IDT/exceptions/FPU/MM
 * on main; ax_exec_selftest() (kernel/exec/exec_selftest.c, -DAX_SELFTEST_EXEC) loads the embedded musl
 * hello, enters ring 3 and exits QEMU through isa-debug-exit. */
#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/arch.h>
#include <ax/random_boot.h>

void ax_exec_selftest(void);

void kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted\n");
#ifndef AX_EXEC_TEST_NO_RNG_BOOT
	random_boot_init();   /* real RNG seeding (L16 T020); main's kmain does not call it yet. Define the macro to leave it unseeded */
#endif
	arch_init();
	ax_exec_selftest();
	for (;;)
		__asm__ volatile("hlt");
}
