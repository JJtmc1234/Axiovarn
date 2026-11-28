/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/log/klog_fmt.c - buffer formatter (Option A: no change to printk.c). Same
 * specifier subset as ax_vprintk, plus z, and width / 0-pad for integers (a superset of ax_vprintk). */
#include <ax/klog.h>

struct bout {
	char *b;
	usize n, len;
};

static void bc(struct bout *o, char c)
{
	if (o->n && o->len + 1 < o->n)
		o->b[o->len] = c;
	o->len++;
}

static void bs(struct bout *o, const char *s)
{
	if (!s)
		s = "(null)";
	while (*s)
		bc(o, *s++);
}

static void bu(struct bout *o, u64 v, unsigned base, int min, char pad)
{
	char t[24];
	int n = 0, i;

	do {
		t[n++] = "0123456789abcdef"[v % base];
		v /= base;
	} while (v);
	for (i = n; i < min; i++)
		bc(o, pad);
	while (n)
		bc(o, t[--n]);
}

int ax_vsnprintk(char *buf, usize n, const char *fmt, va_list ap)
{
	struct bout o = { buf, n, 0 };

	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			bc(&o, *fmt);
			continue;
		}
		int lng = 0, z = 0, width = 0;
		char pad = ' ';

		fmt++;
		if (*fmt == '0') {
			pad = '0';
			fmt++;
		}
		while (*fmt >= '0' && *fmt <= '9')
			width = width * 10 + (*fmt++ - '0');
		while (*fmt == 'l' && lng < 2) {
			lng++;
			fmt++;
		}
		if (*fmt == 'z') {
			z = 1;
			fmt++;
		}
		switch (*fmt) {
		case 's': bs(&o, va_arg(ap, const char *)); break;
		case 'c': bc(&o, (char)va_arg(ap, int)); break;
		case 'd': case 'u': case 'x': {
			int d = *fmt == 'd';
			unsigned base = *fmt == 'x' ? 16 : 10;
			u64 v;

			if (lng == 2)
				v = d ? (u64)va_arg(ap, s64) : va_arg(ap, u64);
			else if (lng == 1 || z)
				v = d ? (u64)(s64)va_arg(ap, long) : (u64)va_arg(ap, unsigned long);
			else
				v = d ? (u64)(s64)va_arg(ap, s32) : (u64)va_arg(ap, u32);
			if (d && (s64)v < 0) {
				bc(&o, '-');
				v = -v;
			}
			bu(&o, v, base, width, pad);
			break;
		}
		case 'p':
			bs(&o, "0x");
			bu(&o, (u64)(uintptr)va_arg(ap, void *), 16, 16, '0');
			break;
		case '%': bc(&o, '%'); break;
		case '\0': goto done;
		default:
			bc(&o, '%');
			bc(&o, *fmt);
			break;
		}
	}
done:
	if (n)
		buf[o.len < n ? o.len : n - 1] = 0;
	return (int)o.len;
}

int ax_snprintk(char *buf, usize n, const char *fmt, ...)
{
	va_list ap;
	int r;

	va_start(ap, fmt);
	r = ax_vsnprintk(buf, n, fmt, ap);
	va_end(ap);
	return r;
}
