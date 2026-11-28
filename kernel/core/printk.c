#include <stdarg.h>
#include <ax/printk.h>
#include <ax/serial.h>

static void default_sink(char c)
{
	if (c == '\n')
		serial_putc('\r');
	serial_putc(c);
}

static ax_log_sink_t sink = default_sink;

void ax_log_set_sink(ax_log_sink_t s)
{
	sink = s ? s : default_sink;
}

static void puts_s(const char *s)
{
	if (!s)
		s = "(null)";
	while (*s)
		sink(*s++);
}

static void put_u(u64 v, unsigned base, int min_digits)
{
	char buf[24];
	int n = 0;

	do {
		buf[n++] = "0123456789abcdef"[v % base];
		v /= base;
	} while (v);
	while (n < min_digits)
		buf[n++] = '0';
	while (n)
		sink(buf[--n]);
}

void ax_vprintk(const char *fmt, va_list ap)
{
	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			sink(*fmt);
			continue;
		}
		int lng = 0;

		fmt++;
		while (*fmt == 'l' && lng < 2) {
			lng++;
			fmt++;
		}
		switch (*fmt) {
		case 's': puts_s(va_arg(ap, const char *)); break;
		case 'c': sink((char)va_arg(ap, int)); break;
		case 'd': case 'u': case 'x': {
			int d = *fmt == 'd';
			unsigned base = *fmt == 'x' ? 16 : 10;
			u64 v;
			int neg = 0;

			if (lng == 2)
				v = d ? (u64)va_arg(ap, s64) : va_arg(ap, u64);
			else if (lng == 1)
				v = d ? (u64)(s64)va_arg(ap, long) : (u64)va_arg(ap, unsigned long);
			else
				v = d ? (u64)(s64)va_arg(ap, s32) : (u64)va_arg(ap, u32);
			if (d && (s64)v < 0) {
				neg = 1;
				v = -v;
			}
			if (neg)
				sink('-');
			put_u(v, base, 1);
			break;
		}
		case 'p':
			puts_s("0x");
			put_u((u64)(uintptr)va_arg(ap, void *), 16, 16);
			break;
		case '%': sink('%'); break;
		case '\0': return;
		default:
			sink('%');
			sink(*fmt);
			break;
		}
	}
}

void printk(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	ax_vprintk(fmt, ap);
	va_end(ap);
}

