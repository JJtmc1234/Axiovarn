/* SPDX-License-Identifier: GPL-3.0-only */
/* Console sink adapter for the terminal: VT parser -> UTF-8 -> cell grid. L03-W05.
 * Known limit: an ESC arriving in the middle of a truncated UTF-8 sequence is
 * consumed by the parser before the decoder sees it, so the partial sequence
 * is only reported (U+FFFD) when the next printable/C0 byte arrives. */
#include <ax/term.h>

static void emit(ax_term_t *t, uint8_t b)
{
	uint32_t cp[2];
	int k = ax_utf8_feed(&t->u8, b, cp);
	for (int i = 0; i < k; i++)
		ax_term_putc(t, cp[i]);
}

static void on_print(void *c, uint8_t b) { emit(((struct ax_term_sink *)c)->term, b); }
static void on_exec(void *c, uint8_t b) { emit(((struct ax_term_sink *)c)->term, b); }

static void on_move(void *c, enum ax_vt_move m, int n)
{
	ax_term_t *t = ((struct ax_term_sink *)c)->term;
	switch (m) {
	case AX_VT_UP:       ax_term_move_rel(t, 0, -n); break;
	case AX_VT_DOWN:     ax_term_move_rel(t, 0, n); break;
	case AX_VT_FORWARD:  ax_term_move_rel(t, n, 0); break;
	case AX_VT_BACK:     ax_term_move_rel(t, -n, 0); break;
	case AX_VT_NEXT_LINE: ax_term_move(t, 0, t->cy + (unsigned)n); break;
	case AX_VT_PREV_LINE: ax_term_move(t, 0, (unsigned)n > t->cy ? 0 : t->cy - (unsigned)n); break;
	case AX_VT_COLUMN:   ax_term_move(t, (unsigned)n, t->cy); break;
	case AX_VT_ROW:      ax_term_move(t, t->cx, (unsigned)n); break;
	}
}

static void on_pos(void *c, int row, int col)
{
	ax_term_move(((struct ax_term_sink *)c)->term, col < 0 ? 0 : (unsigned)col, row < 0 ? 0 : (unsigned)row);
}

static void on_erase_display(void *c, int mode)
{
	ax_term_erase_display(((struct ax_term_sink *)c)->term, mode == 3 ? 2 : mode);
}

static void on_erase_line(void *c, int mode) { ax_term_erase_line(((struct ax_term_sink *)c)->term, mode); }

static unsigned nearest16(uint8_t r, uint8_t g, uint8_t b)
{
	unsigned best = 0; unsigned long bd = ~0ul;
	for (unsigned i = 0; i < AX_TERM_COLORS; i++) {
		long dr = (long)r - (long)((ax_term_palette[i] >> 16) & 255);
		long dg = (long)g - (long)((ax_term_palette[i] >> 8) & 255);
		long db = (long)b - (long)(ax_term_palette[i] & 255);
		unsigned long d = (unsigned long)(dr * dr + dg * dg + db * db);
		if (d < bd) { bd = d; best = i; }
	}
	return best;
}

static uint8_t map_color(const struct ax_vt_color *c, uint8_t def)
{
	if (c->kind == AX_VT_COLOR_DEFAULT) return def;
	if (c->kind == AX_VT_COLOR_RGB) return (uint8_t)nearest16(c->r, c->g, c->b);
	if (c->index < 16) return c->index;
	if (c->index >= 232) { uint8_t v = (uint8_t)(8 + 10 * (c->index - 232)); return (uint8_t)nearest16(v, v, v); }
	unsigned i = c->index - 16, lv[6] = { 0, 95, 135, 175, 215, 255 };
	return (uint8_t)nearest16((uint8_t)lv[i / 36], (uint8_t)lv[(i / 6) % 6], (uint8_t)lv[i % 6]);
}

static void on_sgr(void *c, const struct ax_vt_attr *a)
{
	ax_term_t *t = ((struct ax_term_sink *)c)->term;
	uint8_t fg = map_color(&a->fg, t->def_fg), bg = map_color(&a->bg, t->def_bg);
	/* Bold brightens an indexed or default foreground 0-7 (classic VGA behavior). */
	if ((a->flags & AX_VT_BOLD) && fg < 8 && a->fg.kind != AX_VT_COLOR_RGB) fg |= AX_TERM_BRIGHT;
	if (a->flags & AX_VT_REVERSE) { uint8_t x = fg; fg = bg; bg = x; }
	ax_term_set_fg(t, fg);
	ax_term_set_bg(t, bg);
}

static void on_save(void *c) { ax_term_save_cursor(((struct ax_term_sink *)c)->term); }
static void on_restore(void *c) { ax_term_restore_cursor(((struct ax_term_sink *)c)->term); }

static void on_mode(void *c, int priv, int num, int on)
{
	if (priv && num == 25) ax_term_show_cursor(((struct ax_term_sink *)c)->term, on);
}

static void on_reset(void *c)
{
	ax_term_t *t = ((struct ax_term_sink *)c)->term;
	ax_term_reset_attr(t);
	ax_term_move(t, 0, 0);
	ax_term_erase_display(t, 2);
}

static const struct ax_vt_ops vt_ops = {
	.print = on_print, .execute = on_exec, .cursor_move = on_move, .cursor_pos = on_pos,
	.erase_display = on_erase_display, .erase_line = on_erase_line, .sgr = on_sgr,
	.save_cursor = on_save, .restore_cursor = on_restore, .mode = on_mode, .reset = on_reset,
};

static void sink_write(struct ax_console_sink *s, const char *buf, size_t len)
{
	struct ax_term_sink *ts = s->priv;
	ax_vt_feed_buf(&ts->vt, buf, len);
}

void ax_term_sink_init(struct ax_term_sink *ts, ax_term_t *t, const char *name)
{
	ts->term = t;
	ax_vt_init(&ts->vt, &vt_ops, ts);
	ts->sink = (struct ax_console_sink){ .name = name, .flags = AX_CSINK_FB,
		.write = sink_write, .priv = ts };
}
