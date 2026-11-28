/* SPDX-License-Identifier: GPL-3.0-only */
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

ax_log_sink_t ax_log_get_sink(void)
{
	return sink;
}

static void puts_s(const char *s)
{
	if (!s)
		s = "(null)";
	while (*s)
		sink(*s++);
}

/* Print v in base, right-aligned in width columns. pad0 pads with '0' (after the sign),
 * otherwise with spaces. left is the '-' flag: pad on the right with spaces. */
static void put_num(u64 v, int neg, unsigned base, int width, int pad0, int left)
{
	char buf[24];
	int n = 0;
	int len;

	do {
		buf[n++] = "0123456789abcdef"[v % base];
		v /= base;
	} while (v);
	len = n + neg;
	if (!left && !pad0)
		for (; len < width; len++)
			sink(' ');
	if (neg)
		sink('-');
	if (!left && pad0)
		for (; len < width; len++)
			sink('0');
	while (n)
		sink(buf[--n]);
	if (left)
		for (; len < width; len++)
			sink(' ');
}

static void put_str(const char *s, int width, int left)
{
	int len = 0;

	if (!s)
		s = "(null)";
	while (s[len])
		len++;
	if (!left)
		for (int i = len; i < width; i++)
			sink(' ');
	puts_s(s);
	if (left)
		for (int i = len; i < width; i++)
			sink(' ');
}

#define MAX_WIDTH 64

void ax_vprintk(const char *fmt, va_list ap)
{
	for (; *fmt; fmt++) {
		const char *start = fmt;
		int pad0 = 0, left = 0, alt = 0, width = 0, lng = 0;

		if (*fmt != '%') {
			sink(*fmt);
			continue;
		}
		fmt++;
		for (;; fmt++) {
			if (*fmt == '0')
				pad0 = 1;
			else if (*fmt == '-')
				left = 1;
			else if (*fmt == '#')
				alt = 1;	/* "0x" prefix for a nonzero %x (C semantics) */
			else
				break;
		}
		while (*fmt >= '0' && *fmt <= '9') {
			if (width < MAX_WIDTH)
				width = width * 10 + (*fmt - '0');
			fmt++;
		}
		if (width > MAX_WIDTH)
			width = MAX_WIDTH;
		if (*fmt == 'z') {
			lng = 1;	/* size_t is unsigned long on x86_64 */
			fmt++;
		} else {
			while (*fmt == 'l' && lng < 2) {
				lng++;
				fmt++;
			}
		}
		switch (*fmt) {
		case 's':
			put_str(va_arg(ap, const char *), width, left);
			break;
		case 'c':
			sink((char)va_arg(ap, int));
			break;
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
			if (alt && base == 16 && v) {
				int nd = 0, pad;
				u64 t = v;

				for (; t; t >>= 4)
					nd++;
				pad = width > nd + 2 ? width - nd - 2 : 0;
				if (!left && !pad0)
					for (int i = 0; i < pad; i++)
						sink(' ');
				puts_s("0x");
				put_num(v, 0, 16, pad0 && !left ? (width > 2 ? width - 2 : 0) : 0, pad0 && !left, 0);
				if (left)
					for (int i = 0; i < pad; i++)
						sink(' ');
				break;
			}
			put_num(v, neg, base, width, pad0 && !left, left);
			break;
		}
		case 'p':
			puts_s("0x");
			put_num((u64)(uintptr)va_arg(ap, void *), 0, 16, 16, 1, 0);
			break;
		case '%':
			sink('%');
			break;
		case '\0':
			/* format ended inside a conversion: print what we saw, literally */
			for (const char *c = start; c < fmt; c++)
				sink(*c);
			return;
		default:
			/* Unknown conversion: print it literally and consume NO argument,
			 * so the remaining arguments are not shifted. */
			for (const char *c = start; c <= fmt; c++)
				sink(*c);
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

