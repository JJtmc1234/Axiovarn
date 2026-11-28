/* SPDX-License-Identifier: GPL-3.0-only */
#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/bootcheck.h>
#include <ax/arch.h>
#include <ax/random_boot.h>
#ifdef AX_SYSCALL_BOOT
#include <ax/syscall_boot.h>
#endif
#ifdef AX_SCHED_BOOT
#include <ax/sched_boot.h>
#endif
#include <ax/klog.h>

void kmain(void)
{
	serial_init();
	klog_init();   /* static ring, no allocator; banner below stays the first line */
	printk("Axiovarn kernel booted\n");
	arch_init();                    /* GDT/IDT, mm bring-up (AX_ARCH_ENABLE_MM) */
	random_boot_init();             /* L16 T020: seed the RNG, before anything needs random bytes */
#ifdef AX_SYSCALL_BOOT   /* default OFF: boot log is byte-identical to a kernel without this block */
	printk("syscall: boot ops installed, %u slots\n", ax_syscall_boot_init());
#endif
#ifdef AX_SCHED_BOOT     /* default OFF: adopts the boot context, usermode init; no timer, no preemption */
	ax_sched_boot_init();
#endif
	bootcheck_run();
#ifdef CONFIG_KLOG_DEBUG
	klog_dump_json();
#endif
	bootcheck_finish();
	for (;;)
		__asm__ volatile("hlt");
}
