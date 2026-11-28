#include <stdarg.h>
#include <ax/log.h>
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

static void vprintk(const char *fmt, va_list ap)
{
	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			sink(*fmt);
			continue;
		}
		switch (*++fmt) {
		case 's': puts_s(va_arg(ap, const char *)); break;
		case 'c': sink((char)va_arg(ap, int)); break;
		case 'd': {
			s32 v = va_arg(ap, s32);
			u64 u = (u64)(v < 0 ? -(s64)v : v);
			if (v < 0)
				sink('-');
			put_u(u, 10, 1);
			break;
		}
		case 'u': put_u(va_arg(ap, u32), 10, 1); break;
		case 'x': put_u(va_arg(ap, u32), 16, 1); break;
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
	vprintk(fmt, ap);
	va_end(ap);
}

/* used by panic.c */
void ax_vprintk(const char *fmt, va_list ap)
{
	vprintk(fmt, ap);
}
