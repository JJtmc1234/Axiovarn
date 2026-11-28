/* SPDX-License-Identifier: MIT */
/* QEMU entry for the T008 in-kernel suites (L05-W14). Linked into the kernel with --wrap=kmain so that
 * kernel/core/main.c stays untouched (same mechanism as W08's sched selftest). Exit: isa-debug-exit 0x10 pass
 * (QEMU status 33), 0x11 fail (35). The runner treats a missing END marker as a failure. */
#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/debug_exit.h>

#ifndef T008_FUZZ_ITERS
#define T008_FUZZ_ITERS 20000
#endif
int elf_adv_main(long fuzz_iters);
int dispatch_adv_main(void);

void __wrap_kmain(void)
{
	int rc = 0;
	serial_init();
	printk("Axiovarn kernel booted (T008 selftest build)\n");
	rc |= elf_adv_main(T008_FUZZ_ITERS);
#ifdef T008_WITH_DISPATCH
	rc |= dispatch_adv_main();
#endif
	ax_debug_exit(rc ? AX_EXIT_FAIL : AX_EXIT_PASS);
}
