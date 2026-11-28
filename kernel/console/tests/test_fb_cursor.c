// SPDX-License-Identifier: MIT
// AXT-SRC: ../fb.c ../fb_console.c ../fb_cursor.c ../term_cell.c ../term_sink.c ../utf8.c ../font.c ../font8x16.c ../console.c ../inring.c ../vtparse.c
/* Host tests for the software mouse cursor on an in-memory framebuffer. Host tested only. */
#include "axtest.h"
#include <ax/fb_cursor.h>
#include <ax/fb_console.h>
#include <stdlib.h>

#define FW 64
#define FH 48
#define PX (FW * FH)
static uint32_t pix[PX], ref[PX], snap[PX];
static struct ax_fb fb;
static struct ax_fb_cursor cur;

static void setup_layout(uint8_t rh, uint8_t gh, uint8_t bh)
{
	struct ax_fb_info in = { pix, FW, FH, FW * 4, 32, 8, rh, 8, gh, 8, bh };
	AXT_ASSERT_EQ(ax_fb_init(&fb, &in), AX_FB_OK);
	uint32_t r = 0x9E3779B9u;			/* noisy background: restore must be exact */
	for (int i = 0; i < PX; i++) { r = r * 1664525u + 1013904223u; pix[i] = r; }
	ax_fb_cursor_init(&cur, &fb);
}
static void setup(void) { setup_layout(16, 8, 0); }

static int popcount_sprite(void)
{
	/* count the pixels the sprite flips, using a private cursor on an all-zero framebuffer */
	static uint32_t zero[PX];
	struct ax_fb f; struct ax_fb_cursor c;
	struct ax_fb_info in = { zero, FW, FH, FW * 4, 32, 8, 16, 8, 8, 8, 0 };
	memset(zero, 0, sizeof zero);
	ax_fb_init(&f, &in);
	ax_fb_cursor_init(&c, &f);
	ax_fb_cursor_move_to(&c, 10, 10);
	ax_fb_cursor_show(&c);
	int n = 0;
	for (int i = 0; i < PX; i++) if (zero[i]) n++;
	return n;
}

AXT_TEST(init_hidden_and_centered)
{
	setup();
	memcpy(snap, pix, sizeof pix);
	AXT_ASSERT_EQ(cur.x, FW / 2); AXT_ASSERT_EQ(cur.y, FH / 2);
	AXT_ASSERT(!cur.drawn && !cur.want);
	AXT_ASSERT_MEM_EQ(pix, snap, sizeof pix);
	ax_fb_cursor_move_to(&cur, 5, 5);			/* moving a hidden cursor draws nothing */
	AXT_ASSERT_MEM_EQ(pix, snap, sizeof pix);
}

AXT_TEST(show_hide_restores_exactly)
{
	setup();
	memcpy(snap, pix, sizeof pix);
	ax_fb_cursor_move_to(&cur, 20, 12);
	ax_fb_cursor_show(&cur);
	AXT_ASSERT(memcmp(pix, snap, sizeof pix) != 0);
	ax_fb_cursor_show(&cur);				/* idempotent: no double XOR */
	int changed = 0;
	for (int i = 0; i < PX; i++) if (pix[i] != snap[i]) changed++;
	AXT_ASSERT_EQ(changed, popcount_sprite());
	AXT_ASSERT(changed > 40 && changed < AX_FB_CURSOR_SPRITE_W * AX_FB_CURSOR_SPRITE_H);
	ax_fb_cursor_hide(&cur);
	AXT_ASSERT_MEM_EQ(pix, snap, sizeof pix);
	ax_fb_cursor_hide(&cur);				/* idempotent */
	AXT_ASSERT_MEM_EQ(pix, snap, sizeof pix);
}

AXT_TEST(pixels_are_xored_with_native_white)
{
	setup_layout(0, 8, 16);					/* BGRX layout */
	memcpy(snap, pix, sizeof pix);
	ax_fb_cursor_move_to(&cur, 3, 4);
	ax_fb_cursor_show(&cur);
	AXT_ASSERT_EQ(pix[4 * FW + 3], snap[4 * FW + 3] ^ ax_fb_pack(&fb, 0xFFFFFF));	/* sprite tip */
	AXT_ASSERT_EQ(pix[4 * FW + 4], snap[4 * FW + 4]);	/* right of the tip on row 0: not in the sprite */
	ax_fb_cursor_hide(&cur);
}

AXT_TEST(move_equals_fresh_draw)
{
	setup();
	memcpy(snap, pix, sizeof pix);
	ax_fb_cursor_move_to(&cur, 8, 8);
	ax_fb_cursor_show(&cur);
	ax_fb_cursor_move_to(&cur, 30, 20);
	ax_fb_cursor_move_rel(&cur, 2, 3);			/* now (32,23) */
	AXT_ASSERT_EQ(cur.x, 32); AXT_ASSERT_EQ(cur.y, 23);
	memcpy(ref, snap, sizeof snap);
	memcpy(snap, pix, sizeof pix);
	ax_fb_cursor_hide(&cur);				/* pix is now the clean background */
	memcpy(ref, pix, sizeof pix);
	ax_fb_cursor_show(&cur);
	AXT_ASSERT_MEM_EQ(pix, snap, sizeof pix);		/* sprite at (32,23) only, old position fully restored */
	ax_fb_cursor_hide(&cur);
	AXT_ASSERT_MEM_EQ(pix, ref, sizeof pix);
}

AXT_TEST(clamping_and_edge_clipping)
{
	setup();
	memcpy(snap, pix, sizeof pix);
	ax_fb_cursor_show(&cur);
	ax_fb_cursor_move_to(&cur, -100, -100);
	AXT_ASSERT(cur.x == 0 && cur.y == 0);
	ax_fb_cursor_move_to(&cur, 1000, 1000);
	AXT_ASSERT(cur.x == FW - 1 && cur.y == FH - 1);		/* sprite hangs off the screen: clipped */
	ax_fb_cursor_move_rel(&cur, 50, 50);
	AXT_ASSERT(cur.x == FW - 1 && cur.y == FH - 1);
	ax_fb_cursor_move_rel(&cur, -1000000, -1000000);
	AXT_ASSERT(cur.x == 0 && cur.y == 0);
	ax_fb_cursor_move_rel(&cur, 0x7fffffff, 0x7fffffff);	/* no overflow */
	AXT_ASSERT(cur.x == FW - 1 && cur.y == FH - 1);
	ax_fb_cursor_hide(&cur);
	AXT_ASSERT_MEM_EQ(pix, snap, sizeof pix);		/* clipped drawing restores exactly */
}

AXT_TEST(begin_end_draw_nesting)
{
	setup();
	memcpy(snap, pix, sizeof pix);
	ax_fb_cursor_move_to(&cur, 10, 10);
	ax_fb_cursor_show(&cur);
	ax_fb_cursor_begin_draw(&cur);
	ax_fb_cursor_begin_draw(&cur);
	AXT_ASSERT_MEM_EQ(pix, snap, sizeof pix);		/* sprite removed while drawing */
	ax_fb_cursor_move_to(&cur, 40, 30);			/* moving while suspended draws nothing */
	AXT_ASSERT_MEM_EQ(pix, snap, sizeof pix);
	ax_fb_cursor_end_draw(&cur);
	AXT_ASSERT_MEM_EQ(pix, snap, sizeof pix);		/* still one level deep */
	ax_fb_cursor_end_draw(&cur);
	AXT_ASSERT(memcmp(pix, snap, sizeof pix) != 0);		/* back, at the new position */
	ax_fb_cursor_end_draw(&cur);				/* unbalanced end: harmless */
	AXT_ASSERT(cur.drawn);
	ax_fb_cursor_hide(&cur);
	AXT_ASSERT_MEM_EQ(pix, snap, sizeof pix);
}

AXT_TEST(hidden_cursor_not_redrawn_by_end_draw)
{
	setup();
	memcpy(snap, pix, sizeof pix);
	ax_fb_cursor_begin_draw(&cur);
	ax_fb_cursor_end_draw(&cur);
	AXT_ASSERT_MEM_EQ(pix, snap, sizeof pix);
}

/* ---- attached to the framebuffer console ---- */
static ax_term_cell_t cells[8 * 3];
static struct ax_fbcon con;
static uint32_t pix2[PX];

AXT_TEST(console_output_under_the_sprite_stays_correct)
{
	/* console A: text written while the sprite is shown and attached; console B: same text, no sprite */
	setup();
	struct ax_fb_info in = { pix, FW, FH, FW * 4, 32, 8, 16, 8, 8, 8, 0 };
	AXT_ASSERT_EQ(ax_fb_init(&fb, &in), AX_FB_OK);
	AXT_ASSERT_EQ(ax_fbcon_init(&con, &fb, cells, 8 * 3), 0);	/* 8x3 cells in a 64x48 fb */
	ax_term_show_cursor(&con.term, 0);
	ax_fb_cursor_init(&cur, &fb);
	ax_fb_cursor_move_to(&cur, 4, 4);			/* over the first characters */
	ax_fb_cursor_show(&cur);
	AXT_ASSERT_EQ(ax_fb_cursor_attach(&cur, ax_fbcon_sink(&con)), 0);
	AXT_ASSERT_EQ(ax_fb_cursor_attach(&cur, ax_fbcon_sink(&con)), -1);	/* only one at a time */
	const char *txt = "Hello\nabc def\nline three\nscroll!\nmore";
	ax_fbcon_sink(&con)->write(ax_fbcon_sink(&con), txt, strlen(txt));	/* scrolls too */
	AXT_ASSERT(cur.drawn);
	ax_fb_cursor_hide(&cur);
	memcpy(snap, pix, sizeof pix);				/* A without the sprite */

	static ax_term_cell_t cells2[8 * 3];
	static struct ax_fbcon con2;
	struct ax_fb fb2;
	struct ax_fb_info in2 = { pix2, FW, FH, FW * 4, 32, 8, 16, 8, 8, 8, 0 };
	AXT_ASSERT_EQ(ax_fb_init(&fb2, &in2), AX_FB_OK);
	AXT_ASSERT_EQ(ax_fbcon_init(&con2, &fb2, cells2, 8 * 3), 0);
	ax_term_show_cursor(&con2.term, 0);
	ax_fbcon_sink(&con2)->write(ax_fbcon_sink(&con2), txt, strlen(txt));
	AXT_ASSERT_MEM_EQ(pix2, snap, sizeof pix2);		/* identical: the sprite never corrupted the text */
	ax_fb_cursor_detach(&cur);
	AXT_ASSERT(ax_fbcon_sink(&con)->write != NULL);
	ax_fb_cursor_detach(&cur);				/* second detach is harmless */
}

AXT_TEST(attach_rejects_bad_args)
{
	setup();
	AXT_ASSERT_EQ(ax_fb_cursor_attach(NULL, NULL), -1);
	AXT_ASSERT_EQ(ax_fb_cursor_attach(&cur, NULL), -1);
	struct ax_console_sink s = { 0 };			/* no write method */
	AXT_ASSERT_EQ(ax_fb_cursor_attach(&cur, &s), -1);
}

AXT_SUITE(fb_cursor, init_hidden_and_centered, show_hide_restores_exactly, pixels_are_xored_with_native_white,
	  move_equals_fresh_draw, clamping_and_edge_clipping, begin_end_draw_nesting,
	  hidden_cursor_not_redrawn_by_end_draw, console_output_under_the_sprite_stays_correct,
	  attach_rejects_bad_args)
