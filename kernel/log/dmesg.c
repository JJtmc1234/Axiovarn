/* SPDX-License-Identifier: GPL-3.0-only */
#include <ax/dmesg.h>
#include <ax/syscall.h>

void ax_dmesg_open(struct ax_dmesg_cursor *c, const struct klog_ring *r, u64 since_seq)
{
	u64 first = klog_ring_first_seq(r);

	c->dropped = 0;
	c->next_seq = since_seq < first ? first : since_seq;
}

static usize put(char *buf, usize cap, usize n, const char *s)
{
	while (*s) {
		if (n + 1 < cap)
			buf[n] = *s;
		n++, s++;
	}
	return n;
}

static usize put_u(char *buf, usize cap, usize n, u64 v, int width, char pad)
{
	char tmp[24];
	int len = 0;

	do {
		tmp[len++] = '0' + (char)(v % 10);
		v /= 10;
	} while (v);
	for (; width > len; width--)
		if (n++ + 1 < cap)
			buf[n - 1] = pad;
	while (len) {
		if (n + 1 < cap)
			buf[n] = tmp[len - 1];
		n++, len--;
	}
	return n;
}

/* "[   12.345678] <err> subsys: message\n" */
static long format_plain(const struct klog_record *rec, char *buf, usize cap)
{
	usize n = 0;
	u64 us = rec->ts_ns / 1000;

	n = put(buf, cap, n, "[");
	n = put_u(buf, cap, n, us / 1000000, 5, ' ');
	n = put(buf, cap, n, ".");
	n = put_u(buf, cap, n, us % 1000000, 6, '0');
	n = put(buf, cap, n, "] <");
	n = put(buf, cap, n, klog_level_name(rec->level));
	n = put(buf, cap, n, "> ");
	if (rec->subsys[0]) {
		n = put(buf, cap, n, rec->subsys);
		n = put(buf, cap, n, ": ");
	}
	n = put(buf, cap, n, rec->msg);
	n = put(buf, cap, n, "\n");
	if (n + 1 > cap) {
		buf[0] = 0;
		return -AX_ERANGE;
	}
	buf[n] = 0;
	return (long)n;
}

long ax_dmesg_read(struct ax_dmesg_cursor *c, const struct klog_ring *r, int max_level,
		   int fmt, char *buf, usize cap)
{
	if (!c || !r || !buf || !cap || max_level < 0 ||
	    (fmt != AX_DMESG_PLAIN && fmt != AX_DMESG_JSONL))
		return -AX_EINVAL;
	buf[0] = 0;
	for (;;) {
		struct klog_record rec;
		long n;
		int rc = klog_ring_read(r, c->next_seq, &rec);

		if (rc == KLOG_E_NOTYET)
			return 0;
		if (rc == KLOG_E_OVERWRITTEN) {
			u64 first = klog_ring_first_seq(r);

			c->dropped += first - c->next_seq;
			c->next_seq = first;
			continue;
		}
		/* KLOG_PANIC is numbered 4 but is the most severe: never filtered out. */
		if (rec.level != KLOG_PANIC && rec.level > max_level) {
			c->next_seq++;
			continue;
		}
		if (fmt == AX_DMESG_JSONL) {
			int j = klog_format_json(&rec, buf, cap);

			n = j < 0 ? -AX_ERANGE : j;
		} else {
			n = format_plain(&rec, buf, cap);
		}
		if (n < 0) {
			buf[0] = 0;
			return n;
		}
		c->next_seq++;
		return n;
	}
}
