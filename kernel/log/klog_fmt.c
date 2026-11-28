/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/log/klog_fmt.c - buffer formatter (Option A: no change to printk.c). Same
 * specifier subset as ax_vprintk, plus flags # 0 -, width, X o i, z. Rules below. */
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

/* Format rules (same on every path, so arguments are consumed exactly as C does):
 *   %[flags][width][length]conv
 *   flags:  '#' '0' '-'  (any order, repeats allowed)
 *   width:  decimal digits ('*' is NOT supported)
 *   length: none, l, ll, z
 *   conv:   d i u x X o c s p %
 * '#': x/X print 0x/0X before a NON-ZERO value (zero prints plain "0"); o prints a leading
 *      0 (zero prints "0"); ignored for every other conversion.
 * '0': zero pad numbers after sign/prefix (ignored with '-'). '-': left align.
 * Width pads d i u x X o c s. %p always prints 0x + 16 hex digits.
 * Anything else (unknown flag, '.', '*', h, j, t, unknown conversion, or a spec cut off by
 * the end of the string) is printed LITERALLY from the '%' through the offending character
 * and consumes NO argument: we never guess what an unknown spec meant, so a later %s can
 * never be handed a non-pointer by our own mis-parsing. %% prints '%'. */
static void pad_n(struct bout *o, int n, char c)
{
	while (n-- > 0)
		bc(o, c);
}

static void put_num(struct bout *o, int neg, const char *prefix, u64 v, unsigned base,
		    int upper, int width, int zero, int left)
{
	const char *dig = upper ? "0123456789ABCDEF" : "0123456789abcdef";
	char t[24];
	int n = 0, plen = 0, total;

	do {
		t[n++] = dig[v % base];
		v /= base;
	} while (v);
	while (prefix[plen])
		plen++;
	total = n + plen + (neg ? 1 : 0);
	if (!left && !zero)
		pad_n(o, width - total, ' ');
	if (neg)
		bc(o, '-');
	for (int i = 0; i < plen; i++)
		bc(o, prefix[i]);
	if (!left && zero)
		pad_n(o, width - total, '0');
	while (n)
		bc(o, t[--n]);
	if (left)
		pad_n(o, width - total, ' ');
}

static int slen_of(const char *s)
{
	int n = 0;

	while (s[n])
		n++;
	return n;
}

int ax_vsnprintk(char *buf, usize n, const char *fmt, va_list ap)
{
	struct bout o = { buf, n, 0 };

	while (*fmt) {
		const char *spec = fmt;     /* points at the '%' */
		int alt = 0, zero = 0, left = 0, width = 0, lng = 0, z = 0;
		char cv;

		if (*fmt != '%') {
			bc(&o, *fmt++);
			continue;
		}
		fmt++;
		for (;; fmt++) {
			if (*fmt == '#') alt = 1;
			else if (*fmt == '0') zero = 1;
			else if (*fmt == '-') left = 1;
			else break;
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
		cv = *fmt;
		switch (cv) {
		case 's': {
			const char *str = va_arg(ap, const char *);
			int len;

			if (!str)
				str = "(null)";
			len = slen_of(str);
			if (!left)
				pad_n(&o, width - len, ' ');
			bs(&o, str);
			if (left)
				pad_n(&o, width - len, ' ');
			break;
		}
		case 'c':
			if (!left)
				pad_n(&o, width - 1, ' ');
			bc(&o, (char)va_arg(ap, int));
			if (left)
				pad_n(&o, width - 1, ' ');
			break;
		case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': {
			int sgn = cv == 'd' || cv == 'i';
			unsigned base = cv == 'x' || cv == 'X' ? 16 : cv == 'o' ? 8 : 10;
			const char *prefix = "";
			u64 v;
			int neg = 0;

			if (lng == 2)
				v = sgn ? (u64)va_arg(ap, s64) : va_arg(ap, u64);
			else if (lng == 1 || z)
				v = sgn ? (u64)(s64)va_arg(ap, long) : (u64)va_arg(ap, unsigned long);
			else
				v = sgn ? (u64)(s64)va_arg(ap, s32) : (u64)va_arg(ap, u32);
			if (sgn && (s64)v < 0) {
				neg = 1;
				v = -v;
			}
			if (alt && v) {
				if (cv == 'x') prefix = "0x";
				else if (cv == 'X') prefix = "0X";
				else if (cv == 'o') prefix = "0";
			}
			put_num(&o, neg, prefix, v, base, cv == 'X', width, zero, left);
			break;
		}
		case 'p':
			bs(&o, "0x");
			put_num(&o, 0, "", (u64)(uintptr)va_arg(ap, void *), 16, 0, 16, 1, 0);
			break;
		case '%':
			bc(&o, '%');
			break;
		default:
			/* Unknown or truncated spec: literal, no argument consumed. */
			while (spec < fmt)
				bc(&o, *spec++);
			if (!cv)
				goto done;       /* spec cut off by the end of the string */
			bc(&o, cv);
			break;
		}
		fmt++;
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
