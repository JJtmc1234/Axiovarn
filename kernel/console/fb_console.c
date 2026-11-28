/* SPDX-License-Identifier: GPL-3.0-only */
/* Framebuffer console glue (T007, L03-W03): term_ops over fb.h + font.h.
 * Allocation free and lock free, so the sink is usable from a panic path. */
#include <ax/fb_console.h>
#include <ax/font.h>

static void cursor_hide(struct ax_fbcon *c)
{
	if (!c->cur_shown)
		return;
	ax_fb_xor_rect(c->fb, (int32_t)(c->cur_col * AX_FBCON_CELL_W), (int32_t)(c->cur_row * AX_FBCON_CELL_H),
		       AX_FBCON_CELL_W, AX_FBCON_CELL_H, c->cur_mask);
	c->cur_shown = 0;
}

static void op_draw_cell(void *ctx, unsigned col, unsigned row, const ax_term_cell_t *cell)
{
	struct ax_fbcon *c = ctx;
	if (c->cur_shown && c->cur_col == col && c->cur_row == row)
		c->cur_shown = 0;	/* the cell is fully overwritten, cursor is gone */
	uint32_t cp = cell->ch ? cell->ch : ' ';
	ax_font_draw32(c->fb->info.addr, c->fb->info.pitch, (int)(col * AX_FBCON_CELL_W),
		       (int)(row * AX_FBCON_CELL_H), cp, c->pal[cell->fg & 15], c->pal[cell->bg & 15]);
}

static void op_scroll_up(void *ctx)
{
	struct ax_fbcon *c = ctx;
	cursor_hide(c);		/* un-XOR before the pixels move */
	ax_fb_scroll_up(c->fb, AX_FBCON_CELL_H, ax_term_palette[c->term.def_bg & 15]);
}

static void op_cursor(void *ctx, unsigned old_col, unsigned old_row, unsigned col, unsigned row, int visible)
{
	struct ax_fbcon *c = ctx;
	(void)old_col; (void)old_row;	/* the XOR state is tracked in c, so exact undo needs no old position */
	cursor_hide(c);
	if (!visible || col >= c->term.cols || row >= c->term.rows)
		return;
	const ax_term_cell_t *cell = &c->term.cells[row * c->term.cols + col];
	c->cur_mask = c->pal[cell->fg & 15] ^ c->pal[cell->bg & 15];
	if (!c->cur_mask)
		c->cur_mask = ~0u;	/* fg == bg: still show something */
	ax_fb_xor_rect(c->fb, (int32_t)(col * AX_FBCON_CELL_W), (int32_t)(row * AX_FBCON_CELL_H),
		       AX_FBCON_CELL_W, AX_FBCON_CELL_H, c->cur_mask);
	c->cur_col = col; c->cur_row = row; c->cur_shown = 1;
}

static const ax_term_ops_t fb_ops = { op_draw_cell, op_scroll_up, op_cursor };

int ax_fbcon_init(struct ax_fbcon *c, struct ax_fb *fb, ax_term_cell_t *cells, size_t ncells)
{
	return ax_fbcon_init_clamped(c, fb, cells, ncells, ~0u, ~0u);
}

int ax_fbcon_init_clamped(struct ax_fbcon *c, struct ax_fb *fb, ax_term_cell_t *cells, size_t ncells,
			  unsigned max_cols, unsigned max_rows)
{
	if (!c || !fb || !cells)
		return -1;
	unsigned cols = ax_fbcon_cols(fb), rows = ax_fbcon_rows(fb);
	if (cols > max_cols) cols = max_cols;
	if (rows > max_rows) rows = max_rows;
	if (!cols || !rows || ncells < (size_t)cols * rows)
		return -1;
	c->fb = fb;
	c->cur_shown = 0;
	for (int i = 0; i < AX_TERM_COLORS; i++)
		c->pal[i] = ax_fb_pack(fb, ax_term_palette[i]);
	/* clear everything first so margins (width % 8, height % 16) are the default bg too */
	ax_fb_clear(fb, ax_term_palette[AX_TERM_BLACK]);
	if (ax_term_init(&c->term, cells, cols, rows, &fb_ops, c) != 0)
		return -1;
	ax_term_sink_init(&c->tsink, &c->term, "fb0");
	return 0;
}
