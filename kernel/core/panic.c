#include <ax/log.h>
#include <ax/printk.h>

static const char *const level_name[] = { "ERR", "WARN", "INFO", "DEBUG" };

void ax_log(int level, const char *fmt, ...)
{
	va_list ap;

	if (level < AX_LOG_ERR || level > AX_LOG_DEBUG)
		level = AX_LOG_ERR;
	printk("[%s] ", level_name[level]);
	va_start(ap, fmt);
	ax_vprintk(fmt, ap);
	va_end(ap);
	printk("\n");
}

void ax_panic(const char *fmt, ...)
{
	va_list ap;

	__asm__ volatile("cli");
	printk("\nAXIOVARN PANIC: ");
	va_start(ap, fmt);
	ax_vprintk(fmt, ap);
	va_end(ap);
	printk("\n");
	for (;;)
		__asm__ volatile("hlt");
}
