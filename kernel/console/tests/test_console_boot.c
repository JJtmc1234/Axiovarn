// SPDX-License-Identifier: MIT
// AXT-SRC: ../fb.c ../fb_console.c ../term_cell.c ../term_sink.c ../utf8.c ../font.c ../font8x16.c ../console.c ../inring.c  ../vtparse.c
/* Host tests for ax_console_boot_init, serial+fb configuration, tiny caps. Host tested only. */
#define CONFIG_CONSOLE_SERIAL 1
#define CONFIG_CONSOLE_FB 1
#define AX_CONSOLE_BOOT_MAX_COLS 10
#define AX_CONSOLE_BOOT_MAX_ROWS 5
#include "axtest.h"
#include "../console_boot.c"
#include <stdlib.h>

/* Fake serial backend (the real one is W02's, needs UART hardware). */
static int serial_inits;
static char serial_log[256];
static size_t serial_len;
static void fake_write(struct ax_console_sink *s, const char *b, size_t n)
{ (void)s; for (size_t i = 0; i < n && serial_len < sizeof serial_log - 1; i++) serial_log[serial_len++] = b[i]; }
static struct ax_console_sink fake_serial = { .name = "serial0", .flags = AX_CSINK_SERIAL, .write = fake_write };
int ax_serial_console_init(void) { serial_inits++; return ax_console_register(&fake_serial); }

static uint32_t *mkfb(struct ax_fb_info *in, unsigned w, unsigned h, unsigned bpp)
{
	uint32_t *p = calloc((size_t)w * h, 4);
	*in = (struct ax_fb_info){ p, w, h, w * 4, (uint16_t)bpp, 8, 16, 8, 8, 8, 0 };
	return p;
}
static void reset(void) { serial_inits = 0; serial_len = 0; memset(serial_log, 0, sizeof serial_log); }

AXT_TEST(serial_only_when_no_fb)
{
	reset();
	ax_console_boot_init(NULL);
	AXT_ASSERT_EQ(serial_inits, 1);
	AXT_ASSERT_EQ(ax_console_sink_count(), 1);
	ax_console_puts("hi");
	AXT_ASSERT_STR_EQ(serial_log, "hi");
}

AXT_TEST(serial_and_fb_both_get_output)
{
	reset();
	struct ax_fb_info in; uint32_t *p = mkfb(&in, 40, 32, 32);
	ax_console_boot_init(&in);
	AXT_ASSERT_EQ(ax_console_sink_count(), 2);
	ax_console_write("A", 1);
	AXT_ASSERT_STR_EQ(serial_log, "A");
	int lit = 0; for (int i = 0; i < 40 * 16; i++) if (p[i]) lit++;
	AXT_ASSERT(lit > 0);			/* glyph pixels reached the framebuffer */
	free(p);
}

AXT_TEST(grid_is_clamped_to_caps)
{
	reset();
	struct ax_fb_info in; uint32_t *p = mkfb(&in, 800, 600, 32);	/* 100x37 cells > 10x5 cap */
	ax_console_boot_init(&in);
	AXT_ASSERT_EQ(g_fbcon.term.cols, 10);
	AXT_ASSERT_EQ(g_fbcon.term.rows, 5);
	for (int i = 0; i < 80; i++) ax_console_write("x\n", 2);	/* scroll a lot, must stay in the grid */
	for (unsigned y = 0; y < 600; y++)
		for (unsigned x = 0; x < 800; x++)
			if ((x >= 80 || y >= 80) && p[y * 800 + x]) AXT_FAIL("pixel written outside clamped grid");
	free(p);
}

AXT_TEST(bad_fb_is_not_fatal)
{
	reset();
	struct ax_fb_info in; uint32_t *p = mkfb(&in, 40, 32, 24);	/* 24bpp unsupported */
	ax_console_boot_init(&in);
	AXT_ASSERT_EQ(ax_console_sink_count(), 1);	/* serial only */
	AXT_ASSERT(strstr(serial_log, "framebuffer console unavailable") != NULL);
	struct ax_fb_info tiny = { p, 4, 4, 16, 32, 8, 16, 8, 8, 8, 0 };	/* smaller than a cell */
	reset(); ax_console_boot_init(&tiny);
	AXT_ASSERT_EQ(ax_console_sink_count(), 1);
	AXT_ASSERT(strstr(serial_log, "unavailable") != NULL);
	free(p);
}

AXT_TEST(repeat_call_is_clean)
{
	reset();
	struct ax_fb_info in; uint32_t *p = mkfb(&in, 40, 32, 32);
	ax_console_boot_init(&in);
	ax_console_boot_init(&in);
	AXT_ASSERT_EQ(ax_console_sink_count(), 2);	/* no duplicates */
	free(p);
}

AXT_TEST(winsize_before_init_and_null_args)
{
	unsigned r = 7, c = 7;
	/* runs first in the suite: console not initialised yet */
	AXT_ASSERT_EQ(ax_console_get_winsize(&r, &c), -1);
	AXT_ASSERT(r == 7 && c == 7);
}

AXT_TEST(winsize_fb_is_clamped_grid)
{
	reset();
	struct ax_fb_info in; uint32_t *p = mkfb(&in, 800, 600, 32);	/* caps are 10x5 here */
	ax_console_boot_init(&in);
	unsigned r = 0, c = 0;
	AXT_ASSERT_EQ(ax_console_get_winsize(&r, &c), 0);
	AXT_ASSERT_EQ(r, 5);
	AXT_ASSERT_EQ(c, 10);
	AXT_ASSERT_EQ(ax_console_get_winsize(NULL, &c), -1);
	AXT_ASSERT_EQ(ax_console_get_winsize(&r, NULL), -1);
	free(p);
}

AXT_TEST(winsize_unclamped_small_fb)
{
	reset();
	struct ax_fb_info in; uint32_t *p = mkfb(&in, 40, 32, 32);	/* 5x2 cells, under the caps */
	ax_console_boot_init(&in);
	unsigned r = 0, c = 0;
	AXT_ASSERT_EQ(ax_console_get_winsize(&r, &c), 0);
	AXT_ASSERT(r == 2 && c == 5);
	free(p);
}

AXT_TEST(winsize_serial_only_defaults)
{
	reset();
	ax_console_boot_init(NULL);
	unsigned r = 0, c = 0;
	AXT_ASSERT_EQ(ax_console_get_winsize(&r, &c), 0);
	AXT_ASSERT(r == 24 && c == 80);
	/* a failed fb also falls back to 24x80 */
	struct ax_fb_info in; uint32_t *p = mkfb(&in, 40, 32, 24);
	ax_console_boot_init(&in);
	AXT_ASSERT_EQ(ax_console_get_winsize(&r, &c), 0);
	AXT_ASSERT(r == 24 && c == 80);
	free(p);
}

AXT_SUITE(console_boot, winsize_before_init_and_null_args, winsize_fb_is_clamped_grid,
	  winsize_unclamped_small_fb, winsize_serial_only_defaults, serial_only_when_no_fb, serial_and_fb_both_get_output, grid_is_clamped_to_caps,
	  bad_fb_is_not_fatal, repeat_call_is_clean)
