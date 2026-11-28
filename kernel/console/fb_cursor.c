/* SPDX-License-Identifier: GPL-3.0-only */
/* Software mouse cursor (XOR arrow sprite). See ax/fb_cursor.h. */
#include <ax/fb_cursor.h>

/* Arrow, 11 columns; bit 15 is the leftmost column. Original artwork. */
static const uint16_t sprite[AX_FB_CURSOR_SPRITE_H] = {
	0x8000, 0xC000, 0xE000, 0xF000, 0xF800, 0xFC00, 0xFE00, 0xFF00,
	0xFF80, 0xFFC0, 0xFC00, 0xCC00, 0x8600, 0x0600, 0x0300, 0x0300,
};

static void paint(struct ax_fb_cursor *c)	/* XOR the sprite: draws or erases */
{
	for (unsigned row = 0; row < AX_FB_CURSOR_SPRITE_H; row++) {
		unsigned col = 0;
		while (col < AX_FB_CURSOR_SPRITE_W) {
			if (!(sprite[row] & (0x8000u >> col))) { col++; continue; }
			unsigned run = 1;
			while (col + run < AX_FB_CURSOR_SPRITE_W && (sprite[row] & (0x8000u >> (col + run))))
				run++;
			ax_fb_xor_rect(c->fb, c->x + (int32_t)col, c->y + (int32_t)row, run, 1, c->mask);
			col += run;
		}
	}
}

static void sync(struct ax_fb_cursor *c)	/* make the screen match want/depth */
{
	int should = c->want && c->depth == 0;
	if (should == c->drawn)
		return;
	paint(c);
	c->drawn = (uint8_t)should;
}

void ax_fb_cursor_init(struct ax_fb_cursor *c, struct ax_fb *fb)
{
	c->fb = fb;
	c->x = (int32_t)(fb->info.width / 2);
	c->y = (int32_t)(fb->info.height / 2);
	c->mask = ax_fb_pack(fb, 0xFFFFFF);
	c->want = c->drawn = c->depth = 0;
	c->sink = 0;
	c->orig_write = 0;
}

void ax_fb_cursor_show(struct ax_fb_cursor *c) { c->want = 1; sync(c); }
void ax_fb_cursor_hide(struct ax_fb_cursor *c) { c->want = 0; sync(c); }

static int32_t clamp(int64_t v, int64_t max)
{
	return (int32_t)(v < 0 ? 0 : v > max ? max : v);
}

void ax_fb_cursor_move_to(struct ax_fb_cursor *c, int32_t x, int32_t y)
{
	uint8_t was = c->drawn;
	if (was) { paint(c); c->drawn = 0; }
	c->x = clamp(x, (int64_t)c->fb->info.width - 1);
	c->y = clamp(y, (int64_t)c->fb->info.height - 1);
	if (was) { paint(c); c->drawn = 1; }
}

void ax_fb_cursor_move_rel(struct ax_fb_cursor *c, int32_t dx, int32_t dy)
{
	ax_fb_cursor_move_to(c, (int32_t)clamp((int64_t)c->x + dx, 0x7fffffff), (int32_t)clamp((int64_t)c->y + dy, 0x7fffffff));
}

void ax_fb_cursor_begin_draw(struct ax_fb_cursor *c)
{
	if (c->depth < 255)
		c->depth++;
	sync(c);
}

void ax_fb_cursor_end_draw(struct ax_fb_cursor *c)
{
	if (c->depth)
		c->depth--;
	sync(c);
}

static struct ax_fb_cursor *attached;

static void wrapped_write(struct ax_console_sink *s, const char *buf, size_t len)
{
	struct ax_fb_cursor *c = attached;
	if (!c) return;
	ax_fb_cursor_begin_draw(c);
	c->orig_write(s, buf, len);
	ax_fb_cursor_end_draw(c);
}

int ax_fb_cursor_attach(struct ax_fb_cursor *c, struct ax_console_sink *sink)
{
	if (!c || !sink || !sink->write || attached || c->sink)
		return -1;
	c->sink = sink;
	c->orig_write = sink->write;
	attached = c;
	sink->write = wrapped_write;
	return 0;
}

void ax_fb_cursor_detach(struct ax_fb_cursor *c)
{
	if (!c || attached != c)
		return;
	c->sink->write = c->orig_write;
	c->sink = 0;
	c->orig_write = 0;
	attached = 0;
}
