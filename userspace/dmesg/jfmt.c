/* SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <string.h>
#include "jfmt.h"

static const char *const names[] = { "err", "warn", "info", "debug", "panic" };

int jfmt_level(const char *s)
{
	if (!s || !*s)
		return -1;
	for (int i = 0; i < 4; i++)
		if (!strcmp(s, names[i]))
			return i;
	if (s[1] == 0 && s[0] >= '0' && s[0] <= '3')
		return s[0] - '0';
	return -1;
}

static const char *ws(const char *p)
{
	while (*p == ' ' || *p == '\t')
		p++;
	return p;
}

/* Parse a JSON string at p (pointing at the opening quote) into dst. Returns pointer after
 * the closing quote, or NULL. Handles \" \\ \/ \n \r \t \b \f \u00XX. */
static const char *pstr(const char *p, char *dst, size_t cap)
{
	size_t n = 0;

	if (*p++ != '"')
		return NULL;
	while (*p && *p != '"') {
		unsigned char c = (unsigned char)*p++;

		if (c == '\\') {
			c = (unsigned char)*p++;
			switch (c) {
			case 'n': c = '\n'; break;
			case 'r': c = '\r'; break;
			case 't': c = '\t'; break;
			case 'b': c = '\b'; break;
			case 'f': c = '\f'; break;
			case '"': case '\\': case '/': break;
			case 'u': {
				unsigned v = 0;

				for (int i = 0; i < 4; i++) {
					char h = *p++;

					v <<= 4;
					if (h >= '0' && h <= '9') v |= (unsigned)(h - '0');
					else if (h >= 'a' && h <= 'f') v |= (unsigned)(h - 'a' + 10);
					else if (h >= 'A' && h <= 'F') v |= (unsigned)(h - 'A' + 10);
					else return NULL;
				}
				if (v > 0xff)
					return NULL;	/* klog only emits \u00XX */
				c = (unsigned char)v;
				break;
			}
			default: return NULL;
			}
		}
		if (n + 1 >= cap)
			return NULL;
		dst[n++] = (char)c;
	}
	if (*p != '"')
		return NULL;
	dst[n] = 0;
	return p + 1;
}

static const char *pnum(const char *p, unsigned long long *v)
{
	unsigned long long x = 0;
	int any = 0;

	while (*p >= '0' && *p <= '9') {
		unsigned long long d = (unsigned long long)(*p - '0');

		if (x > (~0ULL - d) / 10)
			return NULL;
		x = x * 10 + d;
		p++, any = 1;
	}
	if (!any)
		return NULL;
	*v = x;
	return p;
}

/* Skip one value of an unknown field: string, number, true/false/null. */
static const char *pskip(const char *p)
{
	char tmp[600];

	if (*p == '"')
		return pstr(p, tmp, sizeof tmp);
	if (*p == '{' || *p == '[')
		return NULL;	/* nested values are not part of schema v1 */
	while (*p && *p != ',' && *p != '}')
		p++;
	return p;
}

int jfmt_parse(const char *p, struct jrec *o)
{
	int have = 0;	/* bit0 seq, bit1 lvl, bit2 msg */

	memset(o, 0, sizeof *o);
	p = ws(p);
	if (*p++ != '{')
		return -1;
	for (;;) {
		char key[16], tmp[16];
		unsigned long long n;

		p = ws(p);
		if (!(p = pstr(p, key, sizeof key)))
			return -1;
		p = ws(p);
		if (*p++ != ':')
			return -1;
		p = ws(p);
		if (!strcmp(key, "seq") || !strcmp(key, "ts") || !strcmp(key, "cpu") ||
		    !strcmp(key, "v")) {
			if (!(p = pnum(p, &n)))
				return -1;
			if (key[0] == 's') o->seq = n, have |= 1;
			else if (key[0] == 't') o->ts = n;
			else if (key[0] == 'c') o->cpu = (unsigned)n;
			else o->v = (int)n;
		} else if (!strcmp(key, "lvl")) {
			if (!(p = pstr(p, tmp, sizeof tmp)))
				return -1;
			if (!strcmp(tmp, "panic"))
				o->lvl = 4;	/* most severe despite the number; never filtered */
			else if ((o->lvl = jfmt_level(tmp)) < 0)
				return -1;
			have |= 2;
		} else if (!strcmp(key, "sub")) {
			if (!(p = pstr(p, o->sub, sizeof o->sub)))
				return -1;
		} else if (!strcmp(key, "msg")) {
			if (!(p = pstr(p, o->msg, sizeof o->msg)))
				return -1;
			have |= 4;
		} else if (!(p = pskip(p))) {
			return -1;
		}
		p = ws(p);
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p++ != '}')
			return -1;
		break;
	}
	p = ws(p);
	if (*p == '\r')
		p++;
	if (*p == '\n')
		p++;
	if (*p)
		return -1;
	return have == 7 ? 0 : -1;
}

int jfmt_text(const struct jrec *r, int hdr, char *buf, size_t cap)
{
	unsigned long long us = r->ts / 1000;
	int n;

	if (!buf || !cap)
		return -1;
	if (hdr)
		n = snprintf(buf, cap, "[%5llu.%06llu] <%s> %s%s%s\n", us / 1000000, us % 1000000,
			     names[r->lvl > 4 ? 3 : r->lvl], r->sub, r->sub[0] ? ": " : "", r->msg);
	else
		n = snprintf(buf, cap, "<%s> %s%s%s\n", names[r->lvl > 4 ? 3 : r->lvl], r->sub,
			     r->sub[0] ? ": " : "", r->msg);
	if (n < 0 || (size_t)n >= cap) {
		buf[0] = 0;
		return -1;
	}
	return n;
}
