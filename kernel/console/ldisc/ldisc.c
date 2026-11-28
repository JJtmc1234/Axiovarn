/* SPDX-License-Identifier: GPL-3.0-only */
/* Axiovarn console line discipline. See kernel/include/ax/ldisc.h. */
#include <ax/ldisc.h>

enum { ES_NONE, ES_ESC, ES_CSI, ES_SS3 };

static void emit(struct ax_ldisc *ld, const char *s, size_t n)
{
	if (ld->echo && n)
		ld->echo(ld->echo_ctx, s, n);
}

static void emit_rep(struct ax_ldisc *ld, char ch, size_t n)
{
	char tmp[32];
	size_t i, k;

	for (i = 0; i < sizeof tmp; i++)
		tmp[i] = ch;
	while (n) {
		k = n < sizeof tmp ? n : sizeof tmp;
		emit(ld, tmp, k);
		n -= k;
	}
}

static void copy_str(char *dst, const char *src, size_t n)
{
	size_t i;

	for (i = 0; i < n; i++)
		dst[i] = src[i];
	dst[n] = 0;
}

static size_t str_len(const char *s)
{
	size_t n = 0;

	while (s[n])
		n++;
	return n;
}

/* Columns: one per UTF-8 character (continuation bytes 0x80..0xBF take none).
 * Wide and combining characters are not modelled (one code point = one cell). */
static int is_cont(uint8_t c)
{
	return (c & 0xC0) == 0x80;
}

static size_t cols(const struct ax_ldisc *ld, size_t a, size_t b)
{
	size_t n = 0;

	for (; a < b; a++)
		if (!is_cont((uint8_t)ld->buf[a]))
			n++;
	return n;
}

static size_t prev_char(const struct ax_ldisc *ld, size_t i) /* i > 0 */
{
	i--;
	while (i > 0 && is_cont((uint8_t)ld->buf[i]))
		i--;
	return i;
}

static size_t next_char(const struct ax_ldisc *ld, size_t i) /* i < len */
{
	i++;
	while (i < ld->len && is_cont((uint8_t)ld->buf[i]))
		i++;
	return i;
}

/* Redraw after buf[from..] changed. Before the change the terminal cursor was
 * `back` columns right of `from` and the screen showed old_cols columns; the
 * buffer now holds the new text with ld->cur final. */
static void refresh(struct ax_ldisc *ld, size_t from, size_t back, size_t old_cols)
{
	size_t new_cols = cols(ld, 0, ld->len);
	size_t pad = old_cols > new_cols ? old_cols - new_cols : 0;

	emit_rep(ld, '\b', back);
	emit(ld, ld->buf + from, ld->len - from);
	emit_rep(ld, ' ', pad);
	emit_rep(ld, '\b', new_cols + pad - cols(ld, 0, ld->cur));
}

static void remove_range(struct ax_ldisc *ld, size_t start, size_t end)
{
	size_t i, n = end - start;

	for (i = end; i <= ld->len; i++) /* includes the NUL */
		ld->buf[i - n] = ld->buf[i];
	ld->len -= n;
}

static void reset_line(struct ax_ldisc *ld)
{
	ld->len = ld->cur = 0;
	ld->buf[0] = 0;
	ld->hist_pos = -1;
}

static void insert_bytes(struct ax_ldisc *ld, const uint8_t *b, size_t n)
{
	size_t i, old_cur = ld->cur, old_cols = cols(ld, 0, ld->len);

	if (ld->len + n > AX_LDISC_LINE_MAX)
		return;
	for (i = ld->len + n; i >= ld->cur + n; i--)
		ld->buf[i] = ld->buf[i - n];
	for (i = 0; i < n; i++)
		ld->buf[ld->cur + i] = (char)b[i];
	ld->cur += n;
	ld->len += n;
	refresh(ld, old_cur, 0, old_cols);
}

static void backspace(struct ax_ldisc *ld)
{
	size_t start, old_cols;

	if (!ld->cur)
		return;
	start = prev_char(ld, ld->cur);
	old_cols = cols(ld, 0, ld->len);
	remove_range(ld, start, ld->cur);
	ld->cur = start;
	refresh(ld, start, 1, old_cols);
}

static void delete_fwd(struct ax_ldisc *ld)
{
	size_t old_cols;

	if (ld->cur >= ld->len)
		return;
	old_cols = cols(ld, 0, ld->len);
	remove_range(ld, ld->cur, next_char(ld, ld->cur));
	refresh(ld, ld->cur, 0, old_cols);
}

static void kill_to_start(struct ax_ldisc *ld) /* Ctrl-U */
{
	size_t back, old_cols;

	if (!ld->cur)
		return;
	back = cols(ld, 0, ld->cur);
	old_cols = cols(ld, 0, ld->len);
	remove_range(ld, 0, ld->cur);
	ld->cur = 0;
	refresh(ld, 0, back, old_cols);
}

static void kill_to_end(struct ax_ldisc *ld) /* Ctrl-K */
{
	size_t old_cols;

	if (ld->cur >= ld->len)
		return;
	old_cols = cols(ld, 0, ld->len);
	ld->len = ld->cur;
	ld->buf[ld->len] = 0;
	refresh(ld, ld->cur, 0, old_cols);
}

static void kill_word(struct ax_ldisc *ld) /* Ctrl-W */
{
	size_t i = ld->cur, back, old_cols;

	while (i > 0 && ld->buf[i - 1] == ' ')
		i--;
	while (i > 0 && ld->buf[i - 1] != ' ')
		i--;
	if (i == ld->cur)
		return;
	back = cols(ld, i, ld->cur);
	old_cols = cols(ld, 0, ld->len);
	remove_range(ld, i, ld->cur);
	ld->cur = i;
	refresh(ld, i, back, old_cols);
}

static void move_left(struct ax_ldisc *ld)
{
	if (ld->cur) {
		ld->cur = prev_char(ld, ld->cur);
		emit(ld, "\b", 1);
	}
}

static void move_right(struct ax_ldisc *ld)
{
	size_t n;

	if (ld->cur < ld->len) {
		n = next_char(ld, ld->cur);
		emit(ld, ld->buf + ld->cur, n - ld->cur);
		ld->cur = n;
	}
}

static void move_home(struct ax_ldisc *ld)
{
	emit_rep(ld, '\b', cols(ld, 0, ld->cur));
	ld->cur = 0;
}

static void move_end(struct ax_ldisc *ld)
{
	emit(ld, ld->buf + ld->cur, ld->len - ld->cur);
	ld->cur = ld->len;
}

static const char *hist_entry(const struct ax_ldisc *ld, size_t i) /* 0 = newest */
{
	return ld->hist[(ld->hist_head + AX_LDISC_HIST_MAX - 1 - i) % AX_LDISC_HIST_MAX];
}

static void load_text(struct ax_ldisc *ld, const char *s, size_t n)
{
	size_t back = cols(ld, 0, ld->cur), old_cols = cols(ld, 0, ld->len);

	copy_str(ld->buf, s, n);
	ld->len = ld->cur = n;
	refresh(ld, 0, back, old_cols);
}

static void hist_up(struct ax_ldisc *ld)
{
	const char *e;

	if (ld->hist_n == 0 || (size_t)(ld->hist_pos + 1) >= ld->hist_n)
		return;
	if (ld->hist_pos < 0) {
		copy_str(ld->saved, ld->buf, ld->len);
		ld->saved_len = ld->len;
	}
	ld->hist_pos++;
	e = hist_entry(ld, (size_t)ld->hist_pos);
	load_text(ld, e, str_len(e));
}

static void hist_down(struct ax_ldisc *ld)
{
	const char *e;

	if (ld->hist_pos < 0)
		return;
	ld->hist_pos--;
	if (ld->hist_pos < 0) {
		load_text(ld, ld->saved, ld->saved_len);
	} else {
		e = hist_entry(ld, (size_t)ld->hist_pos);
		load_text(ld, e, str_len(e));
	}
}

static void hist_push(struct ax_ldisc *ld)
{
	size_t i;

	if (ld->len == 0)
		return;
	if (ld->hist_n) {
		const char *last = hist_entry(ld, 0);

		for (i = 0; i < ld->len && last[i] == ld->buf[i]; i++)
			;
		if (i == ld->len && last[i] == 0)
			return; /* same as newest */
	}
	copy_str(ld->hist[ld->hist_head], ld->buf, ld->len);
	ld->hist_head = (ld->hist_head + 1) % AX_LDISC_HIST_MAX;
	if (ld->hist_n < AX_LDISC_HIST_MAX)
		ld->hist_n++;
}

void ax_ldisc_init(struct ax_ldisc *ld, ax_ldisc_echo_fn echo, void *ctx)
{
	size_t i;

	ld->len = ld->cur = 0;
	ld->buf[0] = 0;
	ld->line[0] = 0;
	ld->line_len = 0;
	for (i = 0; i < AX_LDISC_HIST_MAX; i++)
		ld->hist[i][0] = 0;
	ld->hist_n = ld->hist_head = 0;
	ld->hist_pos = -1;
	ld->saved[0] = 0;
	ld->saved_len = 0;
	ld->esc_state = ES_NONE;
	ld->esc_param = ld->esc_ign = 0;
	ld->u8_len = ld->u8_need = 0;
	ld->echo = echo;
	ld->echo_ctx = ctx;
}

static void esc_dispatch(struct ax_ldisc *ld, uint8_t f, int param)
{
	switch (f) {
	case 'A': hist_up(ld); break;
	case 'B': hist_down(ld); break;
	case 'C': move_right(ld); break;
	case 'D': move_left(ld); break;
	case 'H': move_home(ld); break;
	case 'F': move_end(ld); break;
	case '~':
		if (param == 1 || param == 7)
			move_home(ld);
		else if (param == 4 || param == 8)
			move_end(ld);
		else if (param == 3)
			delete_fwd(ld);
		break;
	default: break;
	}
}

static enum ax_ldisc_event handle(struct ax_ldisc *ld, uint8_t c)
{
	switch (c) {
	case '\r':
	case '\n':
		emit(ld, "\r\n", 2);
		hist_push(ld);
		copy_str(ld->line, ld->buf, ld->len);
		ld->line_len = ld->len;
		reset_line(ld);
		return AX_LDISC_LINE;
	case 0x03: /* Ctrl-C */
		emit(ld, "^C\r\n", 4);
		reset_line(ld);
		return AX_LDISC_INTR;
	case 0x04: /* Ctrl-D */
		if (ld->len == 0)
			return AX_LDISC_EOF;
		delete_fwd(ld);
		return AX_LDISC_NONE;
	case 0x08:
	case 0x7f: backspace(ld); break;
	case 0x15: kill_to_start(ld); break;
	case 0x17: kill_word(ld); break;
	case 0x0b: kill_to_end(ld); break;
	case 0x01: move_home(ld); break;
	case 0x05: move_end(ld); break;
	case 0x02: move_left(ld); break;
	case 0x06: move_right(ld); break;
	case 0x10: hist_up(ld); break;
	case 0x0e: hist_down(ld); break;
	default:
		if (c >= 0x20 && c < 0x7f)
			insert_bytes(ld, &c, 1);
		break; /* other controls and stray bytes >= 0x80 ignored */
	}
	return AX_LDISC_NONE;
}

/* UTF-8 pass-through: a complete, well-formed sequence is stored and echoed
 * unmodified and atomically. Returns 1 if the byte was consumed. A byte that
 * breaks a pending sequence drops it and is then processed normally. */
static int utf8_byte(struct ax_ldisc *ld, uint8_t c)
{
	if (ld->u8_need) {
		if (c >= ld->u8_lo && c <= ld->u8_hi) {
			ld->u8[ld->u8_len++] = c;
			ld->u8_lo = 0x80;
			ld->u8_hi = 0xBF;
			if (--ld->u8_need == 0) {
				insert_bytes(ld, ld->u8, (size_t)ld->u8_len);
				ld->u8_len = 0;
			}
			return 1;
		}
		ld->u8_need = ld->u8_len = 0;
	}
	if (c < 0x80)
		return 0;
	ld->u8_lo = 0x80;
	ld->u8_hi = 0xBF;
	if (c >= 0xC2 && c <= 0xDF) {
		ld->u8_need = 1;
	} else if (c >= 0xE0 && c <= 0xEF) {
		ld->u8_need = 2;
		if (c == 0xE0) ld->u8_lo = 0xA0;
		if (c == 0xED) ld->u8_hi = 0x9F;
	} else if (c >= 0xF0 && c <= 0xF4) {
		ld->u8_need = 3;
		if (c == 0xF0) ld->u8_lo = 0x90;
		if (c == 0xF4) ld->u8_hi = 0x8F;
	} else {
		return 1; /* stray continuation or invalid lead: ignored */
	}
	ld->u8[0] = c;
	ld->u8_len = 1;
	return 1;
}

enum ax_ldisc_event ax_ldisc_input(struct ax_ldisc *ld, uint8_t c)
{
	switch (ld->esc_state) {
	case ES_NONE:
		if (utf8_byte(ld, c))
			return AX_LDISC_NONE;
		if (c == 0x1b) {
			ld->esc_state = ES_ESC;
			return AX_LDISC_NONE;
		}
		return handle(ld, c);
	case ES_ESC:
		if (c == '[') {
			ld->esc_state = ES_CSI;
			ld->esc_param = ld->esc_ign = 0;
			return AX_LDISC_NONE;
		}
		if (c == 'O') {
			ld->esc_state = ES_SS3;
			return AX_LDISC_NONE;
		}
		ld->esc_state = ES_NONE; /* lone ESC: drop it, treat c normally */
		if (c == 0x1b) {
			ld->esc_state = ES_ESC;
			return AX_LDISC_NONE;
		}
		return handle(ld, c);
	case ES_SS3:
		ld->esc_state = ES_NONE;
		if (c >= 0x40 && c <= 0x7e)
			esc_dispatch(ld, c, 0);
		else
			return handle(ld, c);
		return AX_LDISC_NONE;
	default: /* ES_CSI */
		if (c >= '0' && c <= '9') {
			if (!ld->esc_ign && ld->esc_param < 1000)
				ld->esc_param = ld->esc_param * 10 + (c - '0');
		} else if (c == ';') {
			ld->esc_ign = 1; /* keep first parameter, ignore modifiers */
		} else if (c >= 0x20 && c <= 0x3f) {
			/* intermediate/private bytes: ignore */
		} else if (c >= 0x40 && c <= 0x7e) {
			ld->esc_state = ES_NONE;
			esc_dispatch(ld, c, ld->esc_param);
		} else {
			ld->esc_state = ES_NONE; /* malformed: abort, handle byte */
			return handle(ld, c);
		}
		return AX_LDISC_NONE;
	}
}

const char *ax_ldisc_line(const struct ax_ldisc *ld, size_t *len)
{
	if (len)
		*len = ld->line_len;
	return ld->line;
}

const char *ax_ldisc_text(const struct ax_ldisc *ld, size_t *len, size_t *cursor)
{
	if (len)
		*len = ld->len;
	if (cursor)
		*cursor = ld->cur;
	return ld->buf;
}
