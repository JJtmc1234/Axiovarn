/* SPDX-License-Identifier: GPL-3.0-only */
/* Boot-time console glue (T007, L03-W03). See ax/console_boot.h.
 * Always built; the CONFIG_CONSOLE_* guards decide what it references, so a
 * configuration without serial or fb never needs those objects. */
#include <ax/console_boot.h>
#include <ax/console.h>
#ifdef CONFIG_CONSOLE_SERIAL
#include "serial_console.h"
#endif
#ifdef CONFIG_CONSOLE_FB
#include <ax/fb_console.h>

static struct ax_fb g_fb;
static struct ax_fbcon g_fbcon;
static ax_term_cell_t g_cells[AX_CONSOLE_BOOT_MAX_COLS * AX_CONSOLE_BOOT_MAX_ROWS];
#endif

static int g_inited;		/* ax_console_boot_init() has run */
#ifdef CONFIG_CONSOLE_FB
static int g_fb_active;		/* the fb sink is registered */
#endif

int ax_console_get_winsize(unsigned *rows, unsigned *cols)
{
	if (!rows || !cols || !g_inited)
		return -1;
#ifdef CONFIG_CONSOLE_FB
	if (g_fb_active) {
		*rows = g_fbcon.term.rows;
		*cols = g_fbcon.term.cols;
		return 0;
	}
#endif
	*rows = AX_CONSOLE_DEFAULT_ROWS;
	*cols = AX_CONSOLE_DEFAULT_COLS;
	return 0;
}

void ax_console_boot_init(const struct ax_fb_info *fb)
{
	g_inited = 1;
#ifdef CONFIG_CONSOLE_FB
	g_fb_active = 0;
#endif
	ax_console_init();
#ifdef CONFIG_CONSOLE_SERIAL
	(void)ax_serial_console_init();	/* on failure there is nowhere to report; fb may still work */
#endif
#ifdef CONFIG_CONSOLE_FB
	if (fb) {
		int rc = ax_fb_init(&g_fb, fb);
		if (rc == AX_FB_OK)
			rc = ax_fbcon_init_clamped(&g_fbcon, &g_fb, g_cells,
						   sizeof g_cells / sizeof g_cells[0],
						   AX_CONSOLE_BOOT_MAX_COLS, AX_CONSOLE_BOOT_MAX_ROWS);
		else
			rc = -1;
		if (rc == 0)
			rc = ax_console_register(ax_fbcon_sink(&g_fbcon));
		if (rc == 0)
			g_fb_active = 1;
		else
			ax_console_puts("console: framebuffer console unavailable\n");
	}
#else
	(void)fb;
#endif
}
