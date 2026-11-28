/* SPDX-License-Identifier: MIT */
/* jfmt: convert one klog JSONL line to dmesg text. Pure functions, no I/O, host-testable. */
#ifndef DMESG_JFMT_H
#define DMESG_JFMT_H
#include <stddef.h>

struct jrec {
	unsigned long long seq, ts;
	unsigned cpu;
	int lvl;		/* 0 err .. 3 debug, 4 panic (most severe) */
	char sub[32];
	char msg[512];
	int v;
};

/* Parse one line (trailing '\n' optional). Strict for the known fields, unknown fields are
 * ignored. Returns 0 on success, -1 on malformed input (out is unspecified). */
int jfmt_parse(const char *line, struct jrec *out);
/* "[   12.345678] <warn> sub: msg\n" (hdr=0 drops the "[ts] " part). Returns length, or -1
 * if cap is too small. NUL-terminates. */
int jfmt_text(const struct jrec *r, int hdr, char *buf, size_t cap);
/* Level name or number ("warn", "2") to 0..3, -1 if invalid. */
int jfmt_level(const char *s);

#endif
