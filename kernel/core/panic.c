/* SPDX-License-Identifier: GPL-3.0-only */
#include <ax/log.h>
#include <ax/printk.h>
#include <ax/klog.h>
#ifdef AX_BOOT_TEST
#include <ax/debug_exit.h>
#endif

static const char *const level_name[] = { "ERR", "WARN", "INFO", "DEBUG" };

void ax_log(int level, const char *fmt, ...)
{
	va_list ap;

	if (level < AX_LOG_ERR || level > AX_LOG_DEBUG)
		level = AX_LOG_ERR;
	if (klog_ready()) {
		va_start(ap, fmt);
		klog_vwrite(level, "core", fmt, ap);
		va_end(ap);
		return;
	}
	printk("[%s] ", level_name[level]);
	va_start(ap, fmt);
	ax_vprintk(fmt, ap);
	va_end(ap);
	printk("\n");
}

void ax_panic(const char *fmt, ...)
{
	va_list ap, ap2;

	__asm__ volatile("cli");
	printk("\nAXIOVARN PANIC: ");
	va_start(ap, fmt);
	va_copy(ap2, ap);
	ax_vprintk(fmt, ap);
	va_end(ap);
	printk("\n");
	klog_panic(fmt, ap2);   /* after the panic text; bounded, lock-free */
	va_end(ap2);
#ifdef AX_BOOT_TEST
	/* Test builds: give harnesses a deterministic failure (QEMU exit status 35)
	 * instead of a hang. Default builds keep halting. */
	ax_debug_exit(AX_EXIT_FAIL);
#endif
	for (;;)
		__asm__ volatile("hlt");
}
