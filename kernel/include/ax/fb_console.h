/* SPDX-License-Identifier: GPL-3.0-only */
/* Framebuffer console: binds the terminal (term.h, W05), the 8x16 font (font.h, W04)
 * and the framebuffer driver (fb.h) and exposes a console sink (console.h, W01).
 * Owner: L03-W03. UTF-8 decoding and the sink adapter live in term.h (W05). */
#ifndef AX_FB_CONSOLE_H
#define AX_FB_CONSOLE_H

#include <ax/fb.h>
#include <ax/term.h>

struct ax_fbcon {
	struct ax_fb *fb;
	ax_term_t term;
	struct ax_term_sink tsink;
	uint32_t pal[AX_TERM_COLORS];	/* palette packed to the native pixel layout */
	int cur_shown;			/* cursor currently XORed onto the screen */
	unsigned cur_col, cur_row;
	uint32_t cur_mask;		/* native XOR mask used when it was drawn */
};

#define AX_FBCON_CELL_W 8	/* == AX_FONT_W */
#define AX_FBCON_CELL_H 16	/* == AX_FONT_H */

/* Grid size for a framebuffer (leftover pixels at right/bottom stay untouched). */
static inline unsigned ax_fbcon_cols(const struct ax_fb *fb) { return fb->info.width / AX_FBCON_CELL_W; }
static inline unsigned ax_fbcon_rows(const struct ax_fb *fb) { return fb->info.height / AX_FBCON_CELL_H; }

/* cells must hold ax_fbcon_cols*ax_fbcon_rows entries (caller storage, no heap).
 * Clears the screen to the default background. Returns 0, or -1 if the
 * framebuffer is smaller than one cell or ncells is too small. */
int ax_fbcon_init(struct ax_fbcon *c, struct ax_fb *fb, ax_term_cell_t *cells, size_t ncells);

/* Like ax_fbcon_init but the terminal grid is clamped to max_cols x max_rows (top-left of the
 * screen, rest stays background). ncells must hold the clamped grid. Never writes beyond
 * the clamped grid. Returns 0 or -1 as above. */
int ax_fbcon_init_clamped(struct ax_fbcon *c, struct ax_fb *fb, ax_term_cell_t *cells, size_t ncells,
			  unsigned max_cols, unsigned max_rows);

/* The sink to pass to ax_console_register(). Name is "fb0". */
static inline struct ax_console_sink *ax_fbcon_sink(struct ax_fbcon *c) { return &c->tsink.sink; }

#endif
