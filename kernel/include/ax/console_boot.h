/* SPDX-License-Identifier: GPL-3.0-only */
/* Boot-time console bring-up: the single call kmain makes after serial_init().
 * Owner: L03-W03 (T007).
 *
 * ax_console_boot_init():
 *   1. ax_console_init()                       (resets the sink registry)
 *   2. #ifdef CONFIG_CONSOLE_SERIAL: registers the serial sink ("serial0")
 *   3. #ifdef CONFIG_CONSOLE_FB and fb != NULL: validates fb (ax_fb_init), sets up the
 *      framebuffer terminal and registers its sink ("fb0")
 * Serial is registered first so early output and fb failures are visible on serial.
 * No allocator is needed: all storage is static (below). A failed step is skipped,
 * never fatal; if the fb cannot be used a one-line notice goes to the other sinks.
 * Safe to call again (everything is re-initialised). Not thread safe; call once from
 * the boot CPU before other CPUs or interrupts use the console.
 *
 * fb is the boot protocol's framebuffer description (Limine fields map 1:1, see
 * ax/fb.h); NULL means "no framebuffer". The struct is copied, it need not outlive the call.
 *
 * Static terminal storage: AX_CONSOLE_BOOT_MAX_COLS x AX_CONSOLE_BOOT_MAX_ROWS cells
 * (default 256 x 100 = 25600 cells, about 200KB of .bss, enough for 2048x1600 with the
 * 8x16 font). On a bigger screen the text grid is CLAMPED to that size and drawn in the
 * top-left corner; the rest of the screen is cleared and left empty. Nothing overflows.
 * Both caps may be overridden at build time with -D.
 */
#ifndef AX_CONSOLE_BOOT_H
#define AX_CONSOLE_BOOT_H

#include <ax/fb.h>

#ifndef AX_CONSOLE_BOOT_MAX_COLS
#define AX_CONSOLE_BOOT_MAX_COLS 256
#endif
#ifndef AX_CONSOLE_BOOT_MAX_ROWS
#define AX_CONSOLE_BOOT_MAX_ROWS 100
#endif

void ax_console_boot_init(const struct ax_fb_info *fb);

/* Console size for the tty layer (TIOCGWINSZ). Returns 0 and fills the rows and cols outputs:
 *   - the framebuffer terminal's grid (after clamping to the caps above) when the fb sink is active;
 *   - AX_CONSOLE_DEFAULT_ROWS x AX_CONSOLE_DEFAULT_COLS (24x80) otherwise, e.g. serial only.
 * Returns -1, writing nothing, if rows or cols is NULL or ax_console_boot_init() has not run. */
#define AX_CONSOLE_DEFAULT_ROWS 24
#define AX_CONSOLE_DEFAULT_COLS 80
int ax_console_get_winsize(unsigned *rows, unsigned *cols);

#endif
