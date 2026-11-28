// SPDX-License-Identifier: MIT
// AXT-SRC: ../utf8.c
/* Host test for ax/utf8.h. "host tested only": not run in a booted kernel. */
#include "axtest.h"
#include <ax/utf8.h>

#define F AX_UTF8_REPLACEMENT

/* Decode bytes (+flush) and require exactly the expected code points. */
static void check(const uint8_t *in, int len, const uint32_t *exp, int nexp)
{
	struct ax_utf8 d;
	uint32_t got[64], o[2];
	int ng = 0, k;

	ax_utf8_init(&d);
	for (int i = 0; i < len; i++) {
		k = ax_utf8_feed(&d, in[i], o);
		for (int j = 0; j < k; j++)
			got[ng++] = o[j];
	}
	k = ax_utf8_flush(&d, o);
	if (k)
		got[ng++] = o[0];
	AXT_ASSERT_EQ(ng, nexp);
	AXT_ASSERT_MEM_EQ(got, exp, nexp * sizeof *exp);
}

#define B(...) { __VA_ARGS__ }
#define CASE(name, bytes, ...) \
	AXT_TEST(name) { \
		const uint8_t in_[] = bytes; const uint32_t e_[] = { __VA_ARGS__ }; \
		check(in_, sizeof in_, e_, sizeof e_ / sizeof *e_); }

CASE(ascii, B('h','i'), 'h', 'i')
CASE(two_byte, B(0xC3,0xA9), 0xE9)
CASE(three_byte, B(0xE2,0x82,0xAC), 0x20AC)
CASE(four_byte, B(0xF0,0x9F,0x98,0x80), 0x1F600)
CASE(max, B(0xF4,0x8F,0xBF,0xBF), 0x10FFFF)
CASE(boundaries, B(0xC2,0x80, 0xDF,0xBF, 0xE0,0xA0,0x80, 0xEF,0xBF,0xBF, 0xF0,0x90,0x80,0x80),
     0x80, 0x7FF, 0x800, 0xFFFF, 0x10000)
CASE(overlong_c0, B(0xC0,0xAF), F, F)
CASE(overlong_c1, B(0xC1,0xBF), F, F)
CASE(overlong_e0, B(0xE0,0x80,0xAF), F, F, F)
CASE(overlong_f0, B(0xF0,0x80,0x80,0xAF), F, F, F, F)
CASE(surrogate, B(0xED,0xA0,0x80), F, F, F)
CASE(above_10ffff, B(0xF4,0x90,0x80,0x80), F, F, F, F)
CASE(f5_ff, B(0xF5,0xFF), F, F)
CASE(stray_continuation, B(0x80,'a',0xBF), F, 'a', F)
CASE(truncated_2, B(0xC3), F)
CASE(truncated_3, B(0xE2,0x82), F)
CASE(truncated_4, B(0xF0,0x9F,0x98), F)
CASE(interrupted, B(0xE2,0x82,'A'), F, 'A')
CASE(interrupted_by_lead, B(0xE2,0xC3,0xA9), F, 0xE9)
CASE(recover_after_bad, B(0xFF,'o','k'), F, 'o', 'k')

AXT_SUITE(utf8, ascii, two_byte, three_byte, four_byte, max, boundaries,
	overlong_c0, overlong_c1, overlong_e0, overlong_f0, surrogate,
	above_10ffff, f5_ff, stray_continuation, truncated_2, truncated_3,
	truncated_4, interrupted, interrupted_by_lead, recover_after_bad)
