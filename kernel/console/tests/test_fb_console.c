// SPDX-License-Identifier: MIT
// AXT-SRC: ../fb.c ../fb_console.c ../term_cell.c ../term_sink.c ../utf8.c ../font.c ../font8x16.c ../console.c  ../inring.c  ../vtparse.c
/* Host tests for the framebuffer console glue. Host tested only: in-memory fb. */
#include "axtest.h"
#include <ax/fb_console.h>
#include <ax/console.h>
#include <ax/font.h>

#define FW 83		/* not multiples of the cell: 10 cols, 5 rows, margins */
#define FH 85
#define PITCH_PX 90
static uint32_t pix[PITCH_PX * FH];
static uint32_t snap[PITCH_PX * FH];
static ax_term_cell_t cells[10 * 5];
static struct ax_fb fb;
static struct ax_fbcon con;

static void setup(void)
{
	for (int i = 0; i < PITCH_PX * FH; i++) pix[i] = 0xDEADBEEFu;
	struct ax_fb_info in = { pix, FW, FH, PITCH_PX * 4, 32, 8, 16, 8, 8, 8, 0 };
	AXT_ASSERT_EQ(ax_fb_init(&fb, &in), AX_FB_OK);
	AXT_ASSERT_EQ(ax_fbcon_init(&con, &fb, cells, 50), 0);
}
static void out(const char *s) { ax_fbcon_sink(&con)->write(ax_fbcon_sink(&con), s, strlen(s)); }

/* Is glyph cp drawn at cell (col,row) with palette fg/bg? */
static int cell_is(unsigned col, unsigned row, uint32_t cp, int fg, int bg)
{
	const unsigned char *g = ax_font_glyph(cp);
	for (int r = 0; r < 16; r++)
		for (int k = 0; k < 8; k++) {
			uint32_t want = (g[r] & (0x80 >> k)) ? con.pal[fg] : con.pal[bg];
			if (pix[(row * 16 + r) * PITCH_PX + col * 8 + k] != want) return 0;
		}
	return 1;
}
static int padding_intact(void)
{
	for (int y = 0; y < FH; y++)
		for (int x = FW; x < PITCH_PX; x++)
			if (pix[y * PITCH_PX + x] != 0xDEADBEEFu) return 0;
	return 1;
}

AXT_TEST(init_geometry)
{
	setup();
	AXT_ASSERT_EQ(con.term.cols, 10);
	AXT_ASSERT_EQ(con.term.rows, 5);
	AXT_ASSERT(padding_intact());
	AXT_ASSERT_EQ(ax_fbcon_init(&con, &fb, cells, 49), -1);	/* storage too small */
	struct ax_fb_info tiny = { pix, 7, 15, 28, 32, 8, 16, 8, 8, 8, 0 };
	struct ax_fb f2; AXT_ASSERT_EQ(ax_fb_init(&f2, &tiny), AX_FB_OK);
	AXT_ASSERT_EQ(ax_fbcon_init(&con, &f2, cells, 50), -1);	/* smaller than one cell */
}

AXT_TEST(text_renders)
{
	setup();
	ax_term_show_cursor(&con.term, 0);
	out("Hi\n!");
	AXT_ASSERT(cell_is(0, 0, 'H', AX_TERM_WHITE, AX_TERM_BLACK));
	AXT_ASSERT(cell_is(1, 0, 'i', AX_TERM_WHITE, AX_TERM_BLACK));
	AXT_ASSERT(cell_is(0, 1, '!', AX_TERM_WHITE, AX_TERM_BLACK));
	AXT_ASSERT(cell_is(5, 3, ' ', AX_TERM_WHITE, AX_TERM_BLACK));
	AXT_ASSERT(padding_intact());
}

AXT_TEST(utf8_split_across_writes)
{
	setup();
	ax_term_show_cursor(&con.term, 0);
	out("\xC3");		/* first half of U+00E9 */
	out("\xA9");
	AXT_ASSERT(cell_is(0, 0, 0xE9, AX_TERM_WHITE, AX_TERM_BLACK));
	out("\xE2\x82\xAC");	/* U+20AC not in Latin-1 font: shows '?' */
	AXT_ASSERT(cell_is(1, 0, '?', AX_TERM_WHITE, AX_TERM_BLACK));
}

AXT_TEST(scroll_matches_full_redraw)
{
	setup();
	for (int i = 0; i < 14; i++) { char b[16]; snprintf(b, sizeof b, "line%02d\n", i); out(b); }
	out("tail");
	ax_term_show_cursor(&con.term, 0);
	memcpy(snap, pix, sizeof pix);
	ax_term_redraw(&con.term);
	AXT_ASSERT_MEM_EQ(snap, pix, sizeof pix);	/* fast scroll path == repaint */
	AXT_ASSERT(padding_intact());
	AXT_ASSERT(cell_is(0, 4, 't', AX_TERM_WHITE, AX_TERM_BLACK));
}

AXT_TEST(cursor_xor_roundtrip_and_move)
{
	setup();
	ax_term_show_cursor(&con.term, 0);
	out("ab");
	memcpy(snap, pix, sizeof pix);
	ax_term_show_cursor(&con.term, 1);		/* cursor at (2,0) */
	AXT_ASSERT(con.cur_shown && con.cur_col == 2 && con.cur_row == 0);
	AXT_ASSERT(pix[0 * PITCH_PX + 16] == (con.pal[AX_TERM_WHITE] ^ con.pal[AX_TERM_BLACK] ^ con.pal[AX_TERM_BLACK]) ||
		   pix[0 * PITCH_PX + 16] == con.pal[AX_TERM_WHITE]);
	out("c");				/* cursor moves to (3,0), cell 2 redrawn plain */
	AXT_ASSERT(cell_is(2, 0, 'c', AX_TERM_WHITE, AX_TERM_BLACK));
	ax_term_show_cursor(&con.term, 0);
	memcpy(snap, pix, sizeof pix);
	ax_term_redraw(&con.term);
	AXT_ASSERT_MEM_EQ(snap, pix, sizeof pix);	/* no cursor residue anywhere */
}

AXT_TEST(cursor_survives_scroll_without_residue)
{
	setup();
	for (int i = 0; i < 9; i++) out("x\n");	/* cursor visible throughout, scrolling */
	ax_term_show_cursor(&con.term, 0);
	memcpy(snap, pix, sizeof pix);
	ax_term_redraw(&con.term);
	AXT_ASSERT_MEM_EQ(snap, pix, sizeof pix);
}

AXT_TEST(colors_and_console_registry)
{
	setup();
	ax_term_show_cursor(&con.term, 0);
	ax_term_set_fg(&con.term, AX_TERM_RED + AX_TERM_BRIGHT);
	ax_term_set_bg(&con.term, AX_TERM_BLUE);
	out("R");
	AXT_ASSERT(cell_is(0, 0, 'R', AX_TERM_RED + AX_TERM_BRIGHT, AX_TERM_BLUE));
	ax_console_init();
	AXT_ASSERT_EQ(ax_console_register(ax_fbcon_sink(&con)), AX_CON_OK);
	ax_console_write("Z", 1);
	AXT_ASSERT(cell_is(1, 0, 'Z', AX_TERM_RED + AX_TERM_BRIGHT, AX_TERM_BLUE));
	ax_console_emergency_write("Q", 1);	/* panic path reaches the fb */
	AXT_ASSERT(cell_is(2, 0, 'Q', AX_TERM_RED + AX_TERM_BRIGHT, AX_TERM_BLUE));
	AXT_ASSERT(ax_fbcon_sink(&con)->flags & AX_CSINK_FB);
}

AXT_TEST(escape_sequences_reach_the_fb)
{
	setup();
	ax_term_show_cursor(&con.term, 0);
	out("\x1b[31mR\x1b[0mW\x1b[2;3Hq");
	AXT_ASSERT(cell_is(0, 0, 'R', AX_TERM_RED, AX_TERM_BLACK));
	AXT_ASSERT(cell_is(1, 0, 'W', AX_TERM_WHITE, AX_TERM_BLACK));
	AXT_ASSERT(cell_is(2, 1, 'q', AX_TERM_WHITE, AX_TERM_BLACK));
}

AXT_SUITE(fb_console, escape_sequences_reach_the_fb, init_geometry, text_renders, utf8_split_across_writes, scroll_matches_full_redraw,
	  cursor_xor_roundtrip_and_move, cursor_survives_scroll_without_residue, colors_and_console_registry)
