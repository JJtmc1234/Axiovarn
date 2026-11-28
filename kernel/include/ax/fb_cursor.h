/* SPDX-License-Identifier: GPL-3.0-only */
/* Software mouse cursor for the framebuffer console (optional, CONFIG_CONSOLE_FB_CURSOR, default off).
 * Owner: L03-W03 (T035 follow-up). Needs ax/fb.h only; allocation free.
 *
 * The cursor is an arrow sprite drawn by XORing the pixels with white, so drawing it twice at the
 * same place restores the screen exactly and no background has to be saved. The same trick is used
 * by the text cursor (fb_console.c); XOR commutes, so the two never corrupt each other.
 *
 * Rule for callers: anything that overwrites pixels under the sprite (text output, scrolling) must
 * be bracketed by ax_fb_cursor_begin_draw()/ax_fb_cursor_end_draw(), otherwise the sprite is lost
 * and the next XOR would invert the new pixels. ax_fb_cursor_attach() does this for the console
 * sink automatically.
 *
 * Mouse glue: ax_fb_cursor_move_rel(c, pkt.dx, pkt.dy) takes the decoded PS/2 packet directly
 * (dy > 0 is down in both).
 */
#ifndef AX_FB_CURSOR_H
#define AX_FB_CURSOR_H

#include <ax/console.h>
#include <ax/fb.h>

#define AX_FB_CURSOR_SPRITE_W 11
#define AX_FB_CURSOR_SPRITE_H 16

struct ax_fb_cursor {
	struct ax_fb *fb;
	int32_t x, y;		/* hotspot = top-left pixel of the sprite, clamped to the framebuffer */
	uint32_t mask;		/* native XOR mask (white) */
	uint8_t want;		/* visible as far as the user is concerned */
	uint8_t drawn;		/* sprite currently XORed onto the screen */
	uint8_t depth;		/* begin_draw nesting */
	/* console attachment */
	struct ax_console_sink *sink;
	void (*orig_write)(struct ax_console_sink *s, const char *buf, size_t len);
};

/* Hidden, positioned in the middle of the screen. */
void ax_fb_cursor_init(struct ax_fb_cursor *c, struct ax_fb *fb);
void ax_fb_cursor_show(struct ax_fb_cursor *c);
void ax_fb_cursor_hide(struct ax_fb_cursor *c);
/* Absolute / relative move, clamped to [0,width-1] x [0,height-1]. Redraws if visible. */
void ax_fb_cursor_move_to(struct ax_fb_cursor *c, int32_t x, int32_t y);
void ax_fb_cursor_move_rel(struct ax_fb_cursor *c, int32_t dx, int32_t dy);

/* Bracket pixel writes under the sprite (nestable). */
void ax_fb_cursor_begin_draw(struct ax_fb_cursor *c);
void ax_fb_cursor_end_draw(struct ax_fb_cursor *c);

/* Wrap sink->write so every console write is bracketed. One cursor can be attached at a time
 * (module-level state); returns 0, or -1 if one is attached already or an argument is NULL.
 * detach restores the sink's original write method. */
int ax_fb_cursor_attach(struct ax_fb_cursor *c, struct ax_console_sink *sink);
void ax_fb_cursor_detach(struct ax_fb_cursor *c);

#endif
