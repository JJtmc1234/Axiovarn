// SPDX-License-Identifier: MIT
// AXT-SRC: ../console.c ../inring.c
/* console_boot with every backend off: links with no serial/fb objects at all. Host tested only. */
#include "axtest.h"
#include "../console_boot.c"
AXT_TEST(nothing_registered)
{
	struct ax_fb_info in = { 0 };
	ax_console_boot_init(&in);
	ax_console_boot_init(NULL);
	AXT_ASSERT_EQ(ax_console_sink_count(), 0);
}
AXT_TEST(winsize_default_without_backends)
{
	unsigned r = 0, c = 0;
	AXT_ASSERT_EQ(ax_console_get_winsize(&r, &c), -1);	/* not initialised yet */
	ax_console_boot_init(NULL);
	AXT_ASSERT_EQ(ax_console_get_winsize(&r, &c), 0);
	AXT_ASSERT(r == 24 && c == 80);
}
AXT_SUITE(console_boot_none, winsize_default_without_backends, nothing_registered)
