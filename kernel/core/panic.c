#include <stdarg.h>
#include <ax/log.h>

void ax_vprintk(const char *fmt, va_list ap);

void panic(const char *fmt, ...)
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
