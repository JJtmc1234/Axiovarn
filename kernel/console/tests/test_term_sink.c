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


static struct ax_term_sink ts;
static void sink_fresh(void) { fresh(&ops); ax_console_init(); ax_term_sink_init(&ts, &t, "fb0"); ax_console_register(&ts.sink); }
#define S(str) ax_console_write(str, sizeof(str) - 1)

AXT_TEST(sink_registers_and_writes) {
	sink_fresh(); AXT_ASSERT(ts.sink.flags & AX_CSINK_FB);
	ax_console_puts("ok\n"); AXT_ASSERT(CH(0,0) == 'o' && CH(1,0) == 'k' && t.cy == 1);
}
AXT_TEST(sink_cup_and_text) { sink_fresh(); S("\x1b[2;3Hx"); AXT_ASSERT(CH(2,1) == 'x'); }
AXT_TEST(sink_cursor_moves) { sink_fresh(); S("\x1b[3;5H\x1b[2A\x1b[3D"); AXT_ASSERT(t.cy == 0 && t.cx == 1); }
AXT_TEST(sink_sgr_indexed) { sink_fresh(); S("\x1b[31;44mz"); AXT_ASSERT(t.cells[0].fg == AX_TERM_RED && t.cells[0].bg == AX_TERM_BLUE); }
AXT_TEST(sink_sgr_bold_brightens) { sink_fresh(); S("\x1b[1;32mz"); AXT_ASSERT_EQ(t.cells[0].fg, AX_TERM_GREEN | AX_TERM_BRIGHT); }
AXT_TEST(sink_sgr_bright_90) { sink_fresh(); S("\x1b[91mz"); AXT_ASSERT_EQ(t.cells[0].fg, AX_TERM_RED | AX_TERM_BRIGHT); }
AXT_TEST(sink_sgr_reverse_and_reset) {
	sink_fresh(); S("\x1b[7mz\x1b[0my");
	AXT_ASSERT(t.cells[0].fg == AX_TERM_BLACK && t.cells[0].bg == AX_TERM_WHITE);
	AXT_ASSERT(t.cells[1].fg == AX_TERM_WHITE && t.cells[1].bg == AX_TERM_BLACK);
}
/* nearest palette entry to 255,0,0 is 0xaa0000 (index 1), not bright red 0xff5555 */
AXT_TEST(sink_sgr_rgb_nearest) { sink_fresh(); S("\x1b[38;2;255;0;0mz"); AXT_ASSERT_EQ(t.cells[0].fg, AX_TERM_RED); }
AXT_TEST(sink_sgr_256_cube) { sink_fresh(); S("\x1b[38;5;196mz"); AXT_ASSERT_EQ(t.cells[0].fg, AX_TERM_RED); }
AXT_TEST(sink_erase_display) { sink_fresh(); S("abc\x1b[2J"); AXT_ASSERT(CH(0,0) == ' ' && CH(2,0) == ' '); }
AXT_TEST(sink_erase_line) { sink_fresh(); S("abcde\x1b[1;3H\x1b[K"); AXT_ASSERT(CH(1,0) == 'b' && CH(2,0) == ' '); }
AXT_TEST(sink_utf8_and_escape_mix) { sink_fresh(); S("\xc3\xa9\x1b[1;1H\xe2\x82\xac"); AXT_ASSERT_EQ(CH(0,0), 0x20ac); }
AXT_TEST(sink_split_escape_across_writes) { sink_fresh(); S("\x1b["); S("2;2"); S("Hq"); AXT_ASSERT(CH(1,1) == 'q'); }
AXT_TEST(sink_cursor_visibility) {
	sink_fresh(); S("\x1b[?25l"); AXT_ASSERT(!t.cursor_visible); S("\x1b[?25h"); AXT_ASSERT(t.cursor_visible);
}
AXT_TEST(sink_ris_reset) { sink_fresh(); S("\x1b[31mabc\x1b" "c"); AXT_ASSERT(CH(0,0) == ' ' && t.fg == AX_TERM_WHITE && t.cx == 0); }

AXT_SUITE(term_sink, sink_registers_and_writes, sink_cup_and_text, sink_cursor_moves, sink_sgr_indexed,
	sink_sgr_bold_brightens, sink_sgr_bright_90, sink_sgr_reverse_and_reset, sink_sgr_rgb_nearest,
	sink_sgr_256_cube, sink_erase_display, sink_erase_line, sink_utf8_and_escape_mix,
	sink_split_escape_across_writes, sink_cursor_visibility, sink_ris_reset)
