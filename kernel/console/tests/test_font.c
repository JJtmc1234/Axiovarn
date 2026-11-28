// SPDX-License-Identifier: MIT
// AXT-SRC: ../font.c ../font8x16.c
#include "axtest.h"
#include <ax/font.h>

#define W 24
#define H 32
static uint32_t fbuf[H][W];
static uint32_t f2[H][W];
static void plot(void *c, int x, int y, uint32_t rgb) { (void)c; fbuf[y][x] = rgb; }

AXT_TEST(A_shape)
{
	const unsigned char *a = ax_font_glyph('A');
	AXT_ASSERT_EQ(a[2], 0x3c);
	AXT_ASSERT_EQ(a[3], 0x42);
	AXT_ASSERT_EQ(a[7], 0x7e);
}
AXT_TEST(space_blank)
{
	AXT_ASSERT_MEM_EQ(ax_font_glyph(' '), ax_font_glyph(0), 16);
	AXT_ASSERT_EQ(ax_font_glyph(' ')[5], 0);
}
AXT_TEST(latin1_e_acute_differs)
{
	AXT_ASSERT(memcmp(ax_font_glyph(0xE9), ax_font_glyph('e'), 16) != 0);
}
AXT_TEST(latin1_all_present)
{
	AXT_ASSERT(ax_font_glyph(0xFF) == ax_font8x16_data[0xFF]);
}
AXT_TEST(above_latin1_is_question)
{
	AXT_ASSERT(ax_font_glyph(0x263A) == ax_font_glyph('?'));
}
AXT_TEST(draw_opaque_all_128_pixels)
{
	int fg = 0, bg = 0;
	memset(fbuf, 0, sizeof fbuf);
	ax_font_draw(plot, 0, 8, 8, 'A', 0xFFFFFF, 0x112233);
	for (int r = 0; r < 16; r++)
		for (int c = 0; c < 8; c++) {
			uint32_t v = fbuf[8 + r][8 + c];
			AXT_ASSERT(v == 0xFFFFFF || v == 0x112233);
			if (v == 0xFFFFFF) fg++; else bg++;
		}
	AXT_ASSERT_EQ(fg + bg, 128);
	AXT_ASSERT(fg > 0 && bg > 0);
}
AXT_TEST(draw_clean_outside)
{
	memset(fbuf, 0, sizeof fbuf);
	ax_font_draw(plot, 0, 8, 8, 'A', 0xFFFFFF, 0x112233);
	AXT_ASSERT_EQ(fbuf[7][8], 0);
	AXT_ASSERT_EQ(fbuf[24][8], 0);
	AXT_ASSERT_EQ(fbuf[8][7], 0);
	AXT_ASSERT_EQ(fbuf[8][16], 0);
}
AXT_TEST(draw_pixel_position)
{
	memset(fbuf, 0, sizeof fbuf);
	ax_font_draw(plot, 0, 8, 8, 'A', 0xFFFFFF, 0x112233);
	AXT_ASSERT_EQ(fbuf[8 + 2][8 + 2], 0xFFFFFF);
	AXT_ASSERT_EQ(fbuf[8 + 2][8 + 1], 0x112233);
}
AXT_TEST(draw32_matches_generic)
{
	memset(fbuf, 0, sizeof fbuf);
	memset(f2, 0, sizeof f2);
	ax_font_draw(plot, 0, 8, 8, 'A', 0xFFFFFF, 0x112233);
	ax_font_draw32(f2, sizeof f2[0], 8, 8, 'A', 0xFFFFFF, 0x112233);
	AXT_ASSERT_MEM_EQ(f2, fbuf, sizeof f2);
}
AXT_SUITE(font, A_shape, space_blank, latin1_e_acute_differs, latin1_all_present,
	  above_latin1_is_question, draw_opaque_all_128_pixels, draw_clean_outside,
	  draw_pixel_position, draw32_matches_generic)
