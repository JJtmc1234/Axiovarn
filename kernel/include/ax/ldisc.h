/* SPDX-License-Identifier: GPL-3.0-only */
/* Axiovarn console line discipline (T007, L03-W07).
 *
 * Pure C, freestanding (stddef/stdint only), no malloc, no hardware access.
 * Feed it raw input bytes; it edits a line and echoes through a callback.
 *
 * Echo uses only printable bytes, '\b', '\r', '\n' (no ANSI escapes), so any
 * terminal that honours BS works. Known limit: the echo assumes the edited
 * line does not wrap past the terminal width (BS cannot cross a line wrap).
 *
 * UTF-8: well-formed sequences are stored and echoed unmodified, and the
 * cursor, backspace and delete work per character. Malformed or interrupted
 * sequences (stray continuation, overlong, surrogate, > U+10FFFF, truncated)
 * are dropped silently, with no U+FFFD. One code point is assumed to be one
 * display column: wide and combining characters make the BS-based redraw
 * drift. The ldisc never decodes; decoding is the terminal's job (ax/utf8.h).
 */
#ifndef AX_LDISC_H
#define AX_LDISC_H

#include <stddef.h>
#include <stdint.h>

#define AX_LDISC_LINE_MAX 256 /* max BYTES in a line, excluding NUL */
#define AX_LDISC_HIST_MAX 16  /* remembered lines */

/* Called with bytes to display. May be called several times per input byte. */
typedef void (*ax_ldisc_echo_fn)(void *ctx, const char *s, size_t n);

enum ax_ldisc_event {
	AX_LDISC_NONE = 0, /* nothing for the reader yet */
	AX_LDISC_LINE,     /* Enter: a line is ready, see ax_ldisc_line() */
	AX_LDISC_INTR,     /* Ctrl-C: line discarded, deliver interrupt */
	AX_LDISC_EOF       /* Ctrl-D on an empty line */
};

struct ax_ldisc {
	char buf[AX_LDISC_LINE_MAX + 1];
	size_t len, cur;
	char line[AX_LDISC_LINE_MAX + 1]; /* last completed line */
	size_t line_len;
	char hist[AX_LDISC_HIST_MAX][AX_LDISC_LINE_MAX + 1];
	size_t hist_n, hist_head; /* head = next slot to write */
	int hist_pos;             /* -1 = not browsing, 0 = newest */
	char saved[AX_LDISC_LINE_MAX + 1]; /* line being typed before browsing */
	size_t saved_len;
	int esc_state, esc_param, esc_ign;
	uint8_t u8[4], u8_lo, u8_hi; /* pending UTF-8 sequence */
	int u8_len, u8_need;
	ax_ldisc_echo_fn echo;
	void *echo_ctx;
};

/* echo may be NULL (silent). */
void ax_ldisc_init(struct ax_ldisc *ld, ax_ldisc_echo_fn echo, void *ctx);

/* Process one input byte. After AX_LDISC_LINE the line is valid until the
 * next call to ax_ldisc_input(). */
enum ax_ldisc_event ax_ldisc_input(struct ax_ldisc *ld, uint8_t c);

/* Completed line, NUL terminated, without the newline. */
const char *ax_ldisc_line(const struct ax_ldisc *ld, size_t *len);

/* Current edit buffer (NUL terminated), length and cursor index. */
const char *ax_ldisc_text(const struct ax_ldisc *ld, size_t *len, size_t *cursor);

#endif
