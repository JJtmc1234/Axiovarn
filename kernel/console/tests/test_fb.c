// SPDX-License-Identifier: MIT
// AXT-SRC: ../fb.c
/* Host tests for the framebuffer driver on in-memory buffers. Host tested only. */
#include "axtest.h"
#include <ax/fb.h>
#include <stdlib.h>

#define W 10
#define H 6
#define PITCH_PX 12	/* 2 padding pixels per scanline */
#define GUARD 0xDEADBEEFu

static uint32_t buf[PITCH_PX * H];
static struct ax_fb fb;

static void setup(uint8_t rh, uint8_t gh, uint8_t bh)
{
	for (int i = 0; i < PITCH_PX * H; i++) buf[i] = GUARD;
	struct ax_fb_info in = { buf, W, H, PITCH_PX * 4, 32, 8, rh, 8, gh, 8, bh };
	AXT_ASSERT_EQ(ax_fb_init(&fb, &in), AX_FB_OK);
}
static int padding_intact(void)
{
	for (int y = 0; y < H; y++)
		for (int x = W; x < PITCH_PX; x++)
			if (buf[y * PITCH_PX + x] != GUARD) return 0;
	return 1;
}

static void exercise(uint8_t rh, uint8_t gh, uint8_t bh)
{
	setup(rh, gh, bh);
	AXT_ASSERT_EQ(ax_fb_pack(&fb, 0x112233), (0x11u << rh) | (0x22u << gh) | (0x33u << bh));
	ax_fb_putpixel(&fb, 3, 2, 0xA1B2C3);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 3, 2), 0xA1B2C3);
	AXT_ASSERT_EQ(buf[2 * PITCH_PX + 3], ax_fb_pack(&fb, 0xA1B2C3));
	ax_fb_putpixel(&fb, -1, 0, 1); ax_fb_putpixel(&fb, W, 0, 1);
	ax_fb_putpixel(&fb, 0, -1, 1); ax_fb_putpixel(&fb, 0, H, 1);
	AXT_ASSERT(padding_intact());

	ax_fb_clear(&fb, 0x102030);
	ax_fb_fill_rect(&fb, -2, -2, 4, 4, 0xFFFFFF);
	ax_fb_fill_rect(&fb, W - 1, H - 1, 50, 50, 0x00FF00);
	ax_fb_fill_rect(&fb, 100, 100, 5, 5, 0xFF0000);
	ax_fb_fill_rect(&fb, 2, 2, 0, 3, 0xFF0000);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 0, 0), 0xFFFFFF);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 1, 1), 0xFFFFFF);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 2, 0), 0x102030);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 0, 2), 0x102030);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, W - 1, H - 1), 0x00FF00);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 5, 3), 0x102030);
	AXT_ASSERT(padding_intact());

	uint32_t src[12];
	for (int i = 0; i < 12; i++) src[i] = 0x010000u * (i + 1);
	ax_fb_blit(&fb, 1, 1, 3, 4, src, 3);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 1, 1), 0x010000);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 3, 1), 0x030000);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 1, 4), 0x0A0000);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 3, 4), 0x0C0000);
	AXT_ASSERT(padding_intact());
	ax_fb_clear(&fb, 0);
	ax_fb_blit(&fb, -1, -2, 3, 4, src, 3);	/* visible: src cols 1..2, rows 2..3 */
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 0, 0), 0x080000);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 1, 0), 0x090000);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 0, 1), 0x0B0000);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 1, 1), 0x0C0000);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 2, 0), 0);
	AXT_ASSERT(padding_intact());

	for (int y = 0; y < H; y++) ax_fb_fill_rect(&fb, 0, y, W, 1, 0x010101u * (y + 1));
	ax_fb_scroll_up(&fb, 2, 0x778899);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 0, 0), 0x030303);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, W - 1, 3), 0x060606);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 4, 4), 0x778899);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 4, 5), 0x778899);
	AXT_ASSERT(padding_intact());
	ax_fb_scroll_up(&fb, 0, 1);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 0, 0), 0x030303);
	ax_fb_scroll_up(&fb, H, 0x445566);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, 0, 0), 0x445566);
	AXT_ASSERT_EQ(ax_fb_getpixel(&fb, W - 1, H - 1), 0x445566);
}

AXT_TEST(layout_xrgb8888) { exercise(16, 8, 0); }
AXT_TEST(layout_bgrx8888) { exercise(0, 8, 16); }
AXT_TEST(layout_rgbx8888) { exercise(24, 16, 8); }

AXT_TEST(init_rejects)
{
	uint32_t b[16];
	struct ax_fb f;
	struct ax_fb_info ok = { b, 4, 4, 16, 32, 8, 16, 8, 8, 8, 0 }, x;
	AXT_ASSERT_EQ(ax_fb_init(&f, &ok), AX_FB_OK);
	AXT_ASSERT_EQ(f.stride, 4);
	x = ok; x.bpp = 24;  AXT_ASSERT_EQ(ax_fb_init(&f, &x), AX_FB_EUNSUPP);
	x = ok; x.bpp = 16;  AXT_ASSERT_EQ(ax_fb_init(&f, &x), AX_FB_EUNSUPP);
	x = ok; x.addr = NULL; AXT_ASSERT_EQ(ax_fb_init(&f, &x), AX_FB_EINVAL);
	x = ok; x.addr = (char *)b + 1; AXT_ASSERT_EQ(ax_fb_init(&f, &x), AX_FB_EINVAL);
	x = ok; x.width = 0; AXT_ASSERT_EQ(ax_fb_init(&f, &x), AX_FB_EINVAL);
	x = ok; x.height = 0; AXT_ASSERT_EQ(ax_fb_init(&f, &x), AX_FB_EINVAL);
	x = ok; x.pitch = 12; AXT_ASSERT_EQ(ax_fb_init(&f, &x), AX_FB_EINVAL);
	x = ok; x.pitch = 18; AXT_ASSERT_EQ(ax_fb_init(&f, &x), AX_FB_EINVAL);
	x = ok; x.green_shift = 16; AXT_ASSERT_EQ(ax_fb_init(&f, &x), AX_FB_EINVAL);
	x = ok; x.red_size = 0; AXT_ASSERT_EQ(ax_fb_init(&f, &x), AX_FB_EINVAL);
	x = ok; x.red_shift = 28; AXT_ASSERT_EQ(ax_fb_init(&f, &x), AX_FB_EINVAL);
	AXT_ASSERT_EQ(ax_fb_init(NULL, &ok), AX_FB_EINVAL);
	AXT_ASSERT_EQ(ax_fb_init(&f, NULL), AX_FB_EINVAL);
}

AXT_TEST(narrow_channels)
{
	uint32_t b[16];
	struct ax_fb f;
	struct ax_fb_info n = { b, 4, 4, 16, 32, 5, 11, 6, 5, 5, 0 };
	AXT_ASSERT_EQ(ax_fb_init(&f, &n), AX_FB_OK);
	AXT_ASSERT_EQ(ax_fb_pack(&f, 0xFFFFFF), 0xFFFF);
	AXT_ASSERT_EQ(ax_fb_pack(&f, 0), 0);
	AXT_ASSERT_EQ(ax_fb_unpack(&f, 0xFFFF), 0xF8FCF8);
}

AXT_SUITE(fb, layout_xrgb8888, layout_bgrx8888, layout_rgbx8888, init_rejects, narrow_channels)
