/* SPDX-License-Identifier: GPL-3.0-only */
/* Text terminal cell model. Pure C, no libc. See kernel/include/ax/term.h. */
#include <ax/term.h>

const uint32_t ax_term_palette[AX_TERM_COLORS] = {
	0x000000, 0xaa0000, 0x00aa00, 0xaa5500, 0x0000aa, 0xaa00aa, 0x00aaaa, 0xaaaaaa,
	0x555555, 0xff5555, 0x55ff55, 0xffff55, 0x5555ff, 0xff55ff, 0x55ffff, 0xffffff,
};

static ax_term_cell_t blank(const ax_term_t *t)
{
	ax_term_cell_t c = { ' ', t->fg, t->bg };
	return c;
}

static void draw(ax_term_t *t, unsigned col, unsigned row)
{
	t->ops->draw_cell(t->ctx, col, row, &t->cells[row * t->cols + col]);
}

static void update_cursor(ax_term_t *t)
{
	if (t->ops->cursor) {
		unsigned ox = t->rep_cx, oy = t->rep_cy;
		t->rep_cx = t->cx; t->rep_cy = t->cy;
		t->ops->cursor(t->ctx, ox, oy, t->cx, t->cy, t->cursor_visible);
	}
}

static void clear_range(ax_term_t *t, unsigned from, unsigned to) /* [from,to) linear */
{
	ax_term_cell_t b = blank(t);
	for (unsigned i = from; i < to; i++) {
		t->cells[i] = b;
		draw(t, i % t->cols, i / t->cols);
	}
}

void ax_term_redraw(ax_term_t *t)
{
	for (unsigned r = 0; r < t->rows; r++)
		for (unsigned c = 0; c < t->cols; c++)
			draw(t, c, r);
	update_cursor(t);
}

int ax_term_init(ax_term_t *t, ax_term_cell_t *cells, unsigned cols, unsigned rows,
              const ax_term_ops_t *ops, void *ctx)
{
	if (!t || !cells || !ops || !ops->draw_cell || !cols || !rows)
		return -1;
	t->cols = cols; t->rows = rows;
	t->cx = t->cy = 0;
	t->rep_cx = t->rep_cy = 0;
	t->wrap_pending = 0;
	t->cursor_visible = 1;
	t->def_fg = AX_TERM_WHITE; t->def_bg = AX_TERM_BLACK;
	t->fg = t->def_fg; t->bg = t->def_bg;
	t->tab_width = 8;
	t->save_cx = t->save_cy = 0;
	t->cells = cells; t->ops = ops; t->ctx = ctx;
	ax_utf8_init(&t->u8);
	clear_range(t, 0, cols * rows);
	update_cursor(t);
	return 0;
}

static void scroll_up(ax_term_t *t)
{
	unsigned n = t->cols * (t->rows - 1);
	for (unsigned i = 0; i < n; i++)
		t->cells[i] = t->cells[i + t->cols];
	ax_term_cell_t b = blank(t);
	for (unsigned i = n; i < n + t->cols; i++)
		t->cells[i] = b;
	if (t->ops->scroll_up) {
		t->ops->scroll_up(t->ctx);
		for (unsigned c = 0; c < t->cols; c++)
			draw(t, c, t->rows - 1);
	} else {
		for (unsigned r = 0; r < t->rows; r++)
			for (unsigned c = 0; c < t->cols; c++)
				draw(t, c, r);
	}
}

static void newline(ax_term_t *t)
{
	t->wrap_pending = 0;
	if (t->cy + 1 >= t->rows)
		scroll_up(t);
	else
		t->cy++;
}

static void put_glyph(ax_term_t *t, uint32_t cp)
{
	if (t->wrap_pending) {
		t->cx = 0;
		newline(t);
	}
	t->cells[t->cy * t->cols + t->cx] = (ax_term_cell_t){ cp, t->fg, t->bg };
	draw(t, t->cx, t->cy);
	if (t->cx + 1 >= t->cols)
		t->wrap_pending = 1;   /* deferred wrap, like VT100 */
	else
		t->cx++;
}

void ax_term_putc(ax_term_t *t, uint32_t cp)
{
	switch (cp) {
	case '\n': t->cx = 0; newline(t); break;   /* \n is CR+LF for kernel output */
	case '\r': t->cx = 0; t->wrap_pending = 0; break;
	case '\b':
		if (t->wrap_pending) t->wrap_pending = 0;
		else if (t->cx) t->cx--;
		break;
	case '\t': {
		unsigned next = (t->cx / t->tab_width + 1) * t->tab_width;
		if (next >= t->cols) next = t->cols - 1;
		t->cx = next; t->wrap_pending = 0;
		break;
	}
	default:
		if (cp >= 0x20 && cp != 0x7f)
			put_glyph(t, cp);
		break;
	}
	update_cursor(t);
}

void ax_term_write(ax_term_t *t, const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++)
		ax_term_putc(t, (uint8_t)s[i]);
}

void ax_term_move(ax_term_t *t, unsigned col, unsigned row)
{
	t->cx = col >= t->cols ? t->cols - 1 : col;
	t->cy = row >= t->rows ? t->rows - 1 : row;
	t->wrap_pending = 0;
	update_cursor(t);
}

void ax_term_move_rel(ax_term_t *t, int dcol, int drow)
{
	long c = (long)t->cx + dcol, r = (long)t->cy + drow;
	if (c < 0) c = 0;
	if (r < 0) r = 0;
	ax_term_move(t, (unsigned)c, (unsigned)r);
}

void ax_term_set_fg(ax_term_t *t, uint8_t c) { t->fg = c & 15; }
void ax_term_set_bg(ax_term_t *t, uint8_t c) { t->bg = c & 15; }
void ax_term_reset_attr(ax_term_t *t) { t->fg = t->def_fg; t->bg = t->def_bg; }

void ax_term_erase_display(ax_term_t *t, int mode)
{
	unsigned cur = t->cy * t->cols + t->cx, end = t->cols * t->rows;
	if (mode == 0) clear_range(t, cur, end);
	else if (mode == 1) clear_range(t, 0, cur + 1);
	else if (mode == 2) clear_range(t, 0, end);
}

void ax_term_erase_line(ax_term_t *t, int mode)
{
	unsigned start = t->cy * t->cols, cur = start + t->cx, end = start + t->cols;
	if (mode == 0) clear_range(t, cur, end);
	else if (mode == 1) clear_range(t, start, cur + 1);
	else if (mode == 2) clear_range(t, start, end);
}

void ax_term_save_cursor(ax_term_t *t) { t->save_cx = t->cx; t->save_cy = t->cy; }
void ax_term_restore_cursor(ax_term_t *t) { ax_term_move(t, t->save_cx, t->save_cy); }
void ax_term_show_cursor(ax_term_t *t, int v) { t->cursor_visible = !!v; update_cursor(t); }

void ax_term_write_utf8(ax_term_t *t, const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		uint32_t cp[2];
		int k = ax_utf8_feed(&t->u8, (uint8_t)s[i], cp);
		for (int j = 0; j < k; j++)
			ax_term_putc(t, cp[j]);
	}
}
