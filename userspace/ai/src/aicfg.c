/* SPDX-License-Identifier: MIT */
/* aicfg.c: AI mode configuration (T040 phase 0). Implements include/aicfg.h. libc only. */
#include "aicfg.h"

#include <stdio.h>
#include <string.h>

static int is_ws(char c)
{
	return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

const char *aicfg_mode_name(ai_mode m)
{
	switch (m) {
	case AI_DISABLED: return "disabled";
	case AI_ASSISTANT: return "assistant";
	case AI_INTEGRATED: return "integrated";
	case AI_AUTONOMOUS: return "autonomous";
	case AI_UNSET: return "unset";
	}
	return "unset";
}

int aicfg_parse_mode(const char *s, int allow_off, ai_mode *out)
{
	static const struct { const char *name; ai_mode mode; } tab[] = {
		{ "disabled", AI_DISABLED }, { "assistant", AI_ASSISTANT },
		{ "integrated", AI_INTEGRATED }, { "autonomous", AI_AUTONOMOUS },
	};
	size_t len;

	if (s == NULL || out == NULL)
		return -1;
	while (is_ws(*s))
		s++;
	len = strlen(s);
	while (len > 0 && is_ws(s[len - 1]))
		len--;
	if (len == 0)
		return -1;
	if (allow_off && len == 3 && memcmp(s, "off", 3) == 0) {
		*out = AI_DISABLED;
		return 0;
	}
	for (size_t i = 0; i < sizeof tab / sizeof tab[0]; i++) {
		if (strlen(tab[i].name) == len && memcmp(s, tab[i].name, len) == 0) {
			*out = tab[i].mode;
			return 0;
		}
	}
	return -1;
}

ai_mode aicfg_min(ai_mode a, ai_mode b)
{
	if (a == AI_UNSET)
		return b;
	if (b == AI_UNSET)
		return a;
	return a < b ? a : b;
}

int aicfg_read_mode_file(const char *path, ai_mode *out)
{
	char buf[64];
	size_t n;
	FILE *f;

	if (path == NULL || out == NULL)
		return -1;
	f = fopen(path, "r");
	if (f == NULL)
		return -1;
	n = fread(buf, 1, sizeof buf - 1, f);
	if (ferror(f)) {
		fclose(f);
		return -1;
	}
	fclose(f);
	buf[n] = '\0';
	if (memchr(buf, '\0', n) != NULL)
		return -1; /* embedded NUL: invalid */
	return aicfg_parse_mode(buf, 0, out);
}

ai_mode aicfg_cmdline_mode(const char *cmdline)
{
	ai_mode result = AI_UNSET;
	const char *p = cmdline;

	if (cmdline == NULL)
		return AI_UNSET;
	while (*p != '\0') {
		const char *start;
		size_t len;

		while (is_ws(*p))
			p++;
		start = p;
		while (*p != '\0' && !is_ws(*p))
			p++;
		len = (size_t)(p - start);
		if (len >= 3 && memcmp(start, "ai=", 3) == 0) {
			char val[32];
			ai_mode m;

			if (len - 3 >= sizeof val) {
				result = AI_DISABLED; /* absurdly long value: invalid */
				continue;
			}
			memcpy(val, start + 3, len - 3);
			val[len - 3] = '\0';
			if (aicfg_parse_mode(val, 1, &m) == 0)
				result = m;
			else
				result = AI_DISABLED;
		}
	}
	return result;
}

ai_mode aicfg_effective(const aicfg_layers *l)
{
	ai_mode m;

	if (l == NULL)
		return AI_DISABLED;
	m = l->ceiling;
	if (m == AI_UNSET)
		m = AI_DISABLED; /* ceiling is always set; fail closed */
	m = aicfg_min(m, l->cmdline);
	m = aicfg_min(m, l->user);
	if (m > AI_INTEGRATED)
		m = AI_INTEGRATED;
	return m;
}
