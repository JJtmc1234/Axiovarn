// SPDX-License-Identifier: MIT
// AXT-SRC: ../fb.c ../fb_console.c ../term_cell.c ../term_sink.c ../utf8.c ../font.c ../font8x16.c ../console.c ../inring.c  ../vtparse.c
/* console_boot with CONFIG_CONSOLE_SERIAL off: must not reference serial symbols (none linked). Host tested only. */
#define CONFIG_CONSOLE_FB 1
#include "axtest.h"
#include "../console_boot.c"
#include <stdlib.h>
AXT_TEST(fb_only)
{
	uint32_t *p = calloc(40 * 32, 4);
	struct ax_fb_info in = { p, 40, 32, 160, 32, 8, 16, 8, 8, 8, 0 };
	ax_console_boot_init(&in);
	AXT_ASSERT_EQ(ax_console_sink_count(), 1);
	AXT_ASSERT_EQ(g_fbcon.term.cols, 5);	/* 40/8, below the default cap */
	AXT_ASSERT_EQ(g_fbcon.term.rows, 2);
	free(p);
}
AXT_SUITE(console_boot_fb_only, fb_only)
