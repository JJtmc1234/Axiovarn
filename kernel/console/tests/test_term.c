// SPDX-License-Identifier: MIT
// AXT-SRC: ../term_cell.c ../term_sink.c ../utf8.c ../console.c ../inring.c ../vtparse.c
#include "axtest.h"
#include <ax/term.h>


static unsigned draws, scrolls;
static void ev_draw(void *c, unsigned x, unsigned y, const ax_term_cell_t *cell) { (void)c;(void)x;(void)y;(void)cell; draws++; }
static void ev_scroll(void *c) { (void)c; scrolls++; }
static const ax_term_ops_t ops = { ev_draw, ev_scroll, 0 };
static const ax_term_ops_t ops_noscroll = { ev_draw, 0, 0 };
static ax_term_cell_t cells[10 * 4];
static ax_term_t t;
static void fresh(const ax_term_ops_t *o) { ax_term_init(&t, cells, 10, 4, o, 0); draws = scrolls = 0; }
#define CH(c, r) (t.cells[(r) * 10 + (c)].ch)
#define W(s) ax_term_write(&t, s, sizeof(s) - 1)

AXT_TEST(init_bad_args) { AXT_ASSERT_EQ(ax_term_init(&t, 0, 10, 4, &ops, 0), -1); AXT_ASSERT_EQ(ax_term_init(&t, cells, 0, 4, &ops, 0), -1); }
AXT_TEST(init_blank) { fresh(&ops); AXT_ASSERT(CH(0,0) == ' ' && CH(9,3) == ' ' && t.cx == 0 && t.cy == 0); }
AXT_TEST(putc_advances) { fresh(&ops); W("hi"); AXT_ASSERT(CH(0,0) == 'h' && CH(1,0) == 'i' && t.cx == 2); }
AXT_TEST(newline_crlf) { fresh(&ops); W("hi\n"); AXT_ASSERT(t.cx == 0 && t.cy == 1); }
AXT_TEST(deferred_wrap_at_edge) { fresh(&ops); W("abcdefghij"); AXT_ASSERT(t.cx == 9 && t.cy == 0 && t.wrap_pending); }
AXT_TEST(wrap_next_line) { fresh(&ops); W("abcdefghijk"); AXT_ASSERT(CH(0,1) == 'k' && t.cy == 1 && t.cx == 1); }
AXT_TEST(scroll_at_bottom) { fresh(&ops); W("a\nb\nc\nd\ne"); AXT_ASSERT(CH(0,0) == 'b' && CH(0,3) == 'e'); AXT_ASSERT_EQ(scrolls, 1); }
AXT_TEST(scroll_without_fastpath_redraws) { fresh(&ops_noscroll); W("a\nb\nc\nd\ne"); AXT_ASSERT(CH(0,0) == 'b' && draws > 40); }
AXT_TEST(backspace) { fresh(&ops); W("ab\b"); AXT_ASSERT_EQ(t.cx, 1); W("\b\b"); AXT_ASSERT_EQ(t.cx, 0); }
AXT_TEST(tab) { fresh(&ops); W("\t"); AXT_ASSERT_EQ(t.cx, 8); W("\t"); AXT_ASSERT_EQ(t.cx, 9); }
AXT_TEST(cr_returns) { fresh(&ops); W("x\r"); AXT_ASSERT(t.cx == 0 && t.cy == 0); }
AXT_TEST(colors) {
	fresh(&ops); ax_term_set_fg(&t, AX_TERM_RED | AX_TERM_BRIGHT); ax_term_set_bg(&t, AX_TERM_BLUE); W("z");
	AXT_ASSERT(t.cells[0].fg == 9 && t.cells[0].bg == 4);
	ax_term_reset_attr(&t); AXT_ASSERT(t.fg == AX_TERM_WHITE && t.bg == AX_TERM_BLACK);
	ax_term_set_fg(&t, 0x1f); AXT_ASSERT_EQ(t.fg, 15);
}
AXT_TEST(move_clamped) { fresh(&ops); ax_term_move(&t, 99, 99); AXT_ASSERT(t.cx == 9 && t.cy == 3); ax_term_move_rel(&t, -100, -100); AXT_ASSERT(t.cx == 0 && t.cy == 0); }
AXT_TEST(erase_line) {
	fresh(&ops); W("abcde"); ax_term_move(&t, 2, 0); ax_term_erase_line(&t, 0);
	AXT_ASSERT(CH(1,0) == 'b' && CH(2,0) == ' ' && CH(4,0) == ' ');
	fresh(&ops); W("abcde"); ax_term_move(&t, 2, 0); ax_term_erase_line(&t, 1);
	AXT_ASSERT(CH(0,0) == ' ' && CH(2,0) == ' ' && CH(3,0) == 'd');
	ax_term_erase_line(&t, 2); AXT_ASSERT(CH(3,0) == ' ');
}
AXT_TEST(erase_display) {
	fresh(&ops); W("aa\nbb\ncc"); ax_term_move(&t, 1, 1); ax_term_erase_display(&t, 0);
	AXT_ASSERT(CH(0,1) == 'b' && CH(1,1) == ' ' && CH(1,2) == ' ');
	ax_term_erase_display(&t, 1); AXT_ASSERT(CH(0,0) == ' ' && CH(0,1) == ' ');
	W("q"); ax_term_erase_display(&t, 2); AXT_ASSERT(CH(1,1) == ' ' && CH(0,1) == ' ');
}
AXT_TEST(save_restore_cursor) { fresh(&ops); ax_term_move(&t, 3, 2); ax_term_save_cursor(&t); ax_term_move(&t, 0, 0); ax_term_restore_cursor(&t); AXT_ASSERT(t.cx == 3 && t.cy == 2); }
AXT_TEST(control_chars_ignored) { fresh(&ops); W("\a\x01\x7f"); AXT_ASSERT(t.cx == 0 && CH(0,0) == ' '); }
AXT_TEST(move_clears_wrap_pending) { fresh(&ops); W("abcdefghij"); ax_term_move(&t, 9, 0); W("\b"); AXT_ASSERT(t.cx == 8 && !t.wrap_pending); }
AXT_TEST(utf8_two_byte) { fresh(&ops); ax_term_write_utf8(&t, "\xc3\xa9", 2); AXT_ASSERT(CH(0,0) == 0xe9 && t.cx == 1); }
AXT_TEST(utf8_split_across_writes) {
	fresh(&ops); ax_term_write_utf8(&t, "\xe2\x82", 2); AXT_ASSERT_EQ(t.cx, 0);
	ax_term_write_utf8(&t, "\xac", 1); AXT_ASSERT(CH(0,0) == 0x20ac && t.cx == 1);
}
AXT_TEST(utf8_invalid_is_replacement) { fresh(&ops); ax_term_write_utf8(&t, "\xff", 1); AXT_ASSERT(CH(0,0) == 0xfffd); }

static unsigned cur_ox, cur_oy, cur_nx, cur_ny, cur_calls;
static void ev_cursor(void *c, unsigned ox, unsigned oy, unsigned nx, unsigned ny, int v)
{ (void)c; (void)v; cur_ox = ox; cur_oy = oy; cur_nx = nx; cur_ny = ny; cur_calls++; }
AXT_TEST(cursor_reports_old_and_new) {
	static const ax_term_ops_t o = { ev_draw, 0, ev_cursor };
	cur_calls = 0; ax_term_init(&t, cells, 10, 4, &o, 0);
	AXT_ASSERT(cur_calls >= 1 && cur_nx == 0 && cur_ny == 0);
	ax_term_move(&t, 3, 2);
	AXT_ASSERT(cur_ox == 0 && cur_oy == 0 && cur_nx == 3 && cur_ny == 2);
	ax_term_move(&t, 5, 1);
	AXT_ASSERT(cur_ox == 3 && cur_oy == 2 && cur_nx == 5 && cur_ny == 1);
}

AXT_SUITE(term, init_bad_args, init_blank, putc_advances, newline_crlf, deferred_wrap_at_edge, wrap_next_line,
	scroll_at_bottom, scroll_without_fastpath_redraws, backspace, tab, cr_returns, colors, move_clamped,
	erase_line, erase_display, save_restore_cursor, control_chars_ignored, move_clears_wrap_pending,
	utf8_two_byte, utf8_split_across_writes, utf8_invalid_is_replacement, cursor_reports_old_and_new)
