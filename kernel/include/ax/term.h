/* SPDX-License-Identifier: GPL-3.0-only */
/* Axiovarn text terminal: cell grid model (pure C, no libc, host testable).
 * Owner: L03-W05 (T007). Renders through callbacks so it does not depend on
 * fb.h (W03) or the font (W04) directly; the glue layer binds them. */
#ifndef AX_TERM_H
#define AX_TERM_H

#include <stdint.h>
#include <stddef.h>
#include <ax/utf8.h>
#include <ax/console.h>
#include <ax/vtparse.h>

#define AX_TERM_COLORS 16
enum { AX_TERM_BLACK, AX_TERM_RED, AX_TERM_GREEN, AX_TERM_YELLOW, AX_TERM_BLUE, AX_TERM_MAGENTA,
       AX_TERM_CYAN, AX_TERM_WHITE, AX_TERM_BRIGHT = 8 };   /* 0-7 normal, 8-15 bright */

/* RGB (0x00RRGGBB) for the 16 colors. */
extern const uint32_t ax_term_palette[AX_TERM_COLORS];

typedef struct {
	uint32_t ch;      /* code point; 0 or ' ' = blank */
	uint8_t  fg, bg;  /* palette indices 0..15 */
} ax_term_cell_t;

typedef struct ax_term_ops {
	/* Draw one cell at (col,row). Required. */
	void (*draw_cell)(void *ctx, unsigned col, unsigned row, const ax_term_cell_t *c);
	/* Optional fast path: scroll the whole grid up by one row on the display.
	 * The terminal then only redraws the new bottom row. If NULL, every cell
	 * is redrawn. */
	void (*scroll_up)(void *ctx);
	/* Optional: cursor moved or visibility changed. old_* is the position last
	 * reported through this op (or the initial 0,0), so the glue can undraw it.
	 * Called after the grid/scroll update, with the new position. */
	void (*cursor)(void *ctx, unsigned old_col, unsigned old_row,
	               unsigned col, unsigned row, int visible);
} ax_term_ops_t;

typedef struct ax_term {
	unsigned cols, rows;
	unsigned cx, cy;
	unsigned rep_cx, rep_cy;   /* last position reported to ops->cursor */
	int wrap_pending;          /* cursor sits past last column until next glyph */
	int cursor_visible;
	uint8_t fg, bg;            /* current attributes */
	uint8_t def_fg, def_bg;
	unsigned tab_width;
	unsigned save_cx, save_cy;
	struct ax_utf8 u8;         /* decoder state, kept across writes */
	ax_term_cell_t *cells;        /* caller storage, cols*rows entries */
	const ax_term_ops_t *ops;
	void *ctx;
} ax_term_t;

/* Storage is supplied by the caller (cols*rows cells). Returns 0 on success,
 * -1 on bad arguments. Clears the grid and draws it. */
int  ax_term_init(ax_term_t *t, ax_term_cell_t *cells, unsigned cols, unsigned rows,
               const ax_term_ops_t *ops, void *ctx);

/* Output. \n acts as CR+LF. Handles \r \b \t \a(ignored) and printable code points >= 0x20.
 * Other control characters are dropped. Wraps at the right edge, scrolls at
 * the bottom. */
void ax_term_putc(ax_term_t *t, uint32_t cp);
void ax_term_write(ax_term_t *t, const char *s, size_t n);   /* bytes as Latin-1, no decoding */
/* UTF-8 bytes; decoder state persists across calls (sequences may be split). */
void ax_term_write_utf8(ax_term_t *t, const char *s, size_t n);

/* Console sink (flags AX_CSINK_FB) feeding a terminal: bytes go through the
 * VT parser (W06); printable and C0 bytes then through the UTF-8 decoder (W14)
 * into ax_term_putc; CSI cursor/erase/SGR drive the ax_term_* primitives. Caller
 * registers &ts->sink with ax_console_register(). */
struct ax_term_sink { struct ax_console_sink sink; ax_term_t *term; struct ax_vt vt; };
void ax_term_sink_init(struct ax_term_sink *ts, ax_term_t *t, const char *name);

/* Primitives for the escape parser (W06). Coordinates are 0-based and clamped. */
void ax_term_move(ax_term_t *t, unsigned col, unsigned row);           /* absolute */
void ax_term_move_rel(ax_term_t *t, int dcol, int drow);               /* clamped, no scroll */
void ax_term_set_fg(ax_term_t *t, uint8_t c);                          /* c & 15 */
void ax_term_set_bg(ax_term_t *t, uint8_t c);
void ax_term_reset_attr(ax_term_t *t);
void ax_term_erase_display(ax_term_t *t, int mode);   /* 0 cursor->end, 1 start->cursor, 2 all */
void ax_term_erase_line(ax_term_t *t, int mode);      /* same modes, current line */
void ax_term_save_cursor(ax_term_t *t);
void ax_term_restore_cursor(ax_term_t *t);
void ax_term_show_cursor(ax_term_t *t, int visible);
void ax_term_redraw(ax_term_t *t);                    /* repaint every cell */

#endif
