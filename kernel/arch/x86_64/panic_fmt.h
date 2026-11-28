/* SPDX-License-Identifier: GPL-3.0-only */
/* panic_fmt.h - the exception/panic printf (T034 follow-up, L04-W02). Lock-free, allocation-free, no dependence on klog or printk,
 * stdint/stdarg only, so a host test can include it. Grammar (same as klog_fmt, L14-W01):
 *     %[flags # 0 -][width][l|ll|z]conv      conv: s c d i u x X o p %
 * Every RECOGNISED spec consumes its argument. An unknown flag/length/conversion prints the spec text literally (from '%' through the
 * offending character) and consumes NOTHING, so a later %s can never read an integer as a pointer. '*' width is not supported (literal).
 * '#': x/X print 0x/0X before a non-zero value, o a leading 0; '0' pads with zeros after the sign/prefix (ignored with '-');
 * '-' left-justifies. %p prints 0x and 16 hex digits (width ignored). */
#ifndef AX_PANIC_FMT_H
#define AX_PANIC_FMT_H

#include <stdarg.h>
#include <stdint.h>

typedef void (*ax_pfmt_putc_fn)(char);

static inline void ax_pfmt_pad(ax_pfmt_putc_fn put, int n, char c)
{
	while (n-- > 0)
		put(c);
}

static inline int ax_pfmt_strlen(const char *s)
{
	int n = 0;
	while (s[n])
		n++;
	return n;
}

static inline void ax_pfmt_num(ax_pfmt_putc_fn put, int neg, const char *prefix, uint64_t v, unsigned base,
			       int upper, int width, int zero, int left)
{
	char buf[24];
	int n = 0;
	const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";

	do { buf[n++] = digits[v % base]; v /= base; } while (v);
	int plen = ax_pfmt_strlen(prefix);
	int total = n + plen + (neg ? 1 : 0);
	if (!left && !zero)
		ax_pfmt_pad(put, width - total, ' ');
	if (neg)
		put('-');
	for (int i = 0; i < plen; i++)
		put(prefix[i]);
	if (!left && zero)
		ax_pfmt_pad(put, width - total, '0');
	while (n)
		put(buf[--n]);
	if (left)
		ax_pfmt_pad(put, width - total, ' ');
}

static inline void ax_pfmt_vformat(ax_pfmt_putc_fn put, const char *f, va_list ap)
{
	for (; *f; f++) {
		if (*f != '%') {
			if (*f == '\n')
				put('\r');
			put(*f);
			continue;
		}
		const char *spec = f;
		int alt = 0, zero = 0, left = 0, width = 0, lng = 0;
		f++;
		for (;; f++) {
			if (*f == '#') alt = 1;
			else if (*f == '0') zero = 1;
			else if (*f == '-') left = 1;
			else break;
		}
		while (*f >= '0' && *f <= '9')
			width = width * 10 + (*f++ - '0');
		if (*f == 'l') { lng = 1; f++; if (*f == 'l') f++; }
		else if (*f == 'z') { lng = 1; f++; }
		switch (*f) {
		case 's': {
			const char *s = va_arg(ap, const char *);
			if (!s) s = "(null)";
			int len = ax_pfmt_strlen(s);
			if (!left) ax_pfmt_pad(put, width - len, ' ');
			for (; *s; s++) {
				if (*s == '\n') put('\r');
				put(*s);
			}
			if (left) ax_pfmt_pad(put, width - len, ' ');
			break;
		}
		case 'c':
			if (!left) ax_pfmt_pad(put, width - 1, ' ');
			put((char)va_arg(ap, int));
			if (left) ax_pfmt_pad(put, width - 1, ' ');
			break;
		case 'd':
		case 'i': {
			int64_t v = lng ? (int64_t)va_arg(ap, long) : (int64_t)va_arg(ap, int);
			int neg = v < 0;
			ax_pfmt_num(put, neg, "", neg ? -(uint64_t)v : (uint64_t)v, 10, 0, width, zero, left);
			break;
		}
		case 'u':
			ax_pfmt_num(put, 0, "", lng ? va_arg(ap, unsigned long) : va_arg(ap, unsigned), 10, 0, width, zero, left);
			break;
		case 'x':
		case 'X': {
			uint64_t v = lng ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
			ax_pfmt_num(put, 0, (alt && v) ? (*f == 'X' ? "0X" : "0x") : "", v, 16, *f == 'X', width, zero, left);
			break;
		}
		case 'o': {
			uint64_t v = lng ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
			ax_pfmt_num(put, 0, (alt && v) ? "0" : "", v, 8, 0, width, zero, left);
			break;
		}
		case 'p': {
			uint64_t v = (uint64_t)(uintptr_t)va_arg(ap, void *);
			put('0'); put('x');
			for (int i = 15; i >= 0; i--)
				put("0123456789abcdef"[(v >> (i * 4)) & 0xf]);
			break;
		}
		case '%':
			put('%');
			break;
		default: {
			/* unknown (or end of string): print the spec text as written and consume nothing */
			const char *end = *f ? f + 1 : f;
			for (const char *q = spec; q < end; q++)
				put(*q);
			if (!*f)
				return;
			break;
		}
		}
	}
}

#endif
