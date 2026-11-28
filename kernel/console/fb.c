/* SPDX-License-Identifier: GPL-3.0-only */
/* Axiovarn framebuffer driver (T007, L03-W03). See kernel/include/ax/fb.h. */
#include <ax/fb.h>

static int chan_ok(uint8_t size, uint8_t shift)
{
	return size >= 1 && size <= 8 && (unsigned)size + shift <= 32;
}

static uint32_t chan_mask(uint8_t size, uint8_t shift)
{
	return (uint32_t)((1u << size) - 1u) << shift;	/* size <= 8, no UB */
}

int ax_fb_init(struct ax_fb *fb, const struct ax_fb_info *info)
{
	if (!fb || !info || !info->addr || ((uintptr_t)info->addr & 3u))
		return AX_FB_EINVAL;
	if (info->bpp != 32)
		return AX_FB_EUNSUPP;
	if (!info->width || !info->height || (info->pitch & 3u) ||
	    info->pitch / 4 < info->width)
		return AX_FB_EINVAL;
	if (!chan_ok(info->red_size, info->red_shift) ||
	    !chan_ok(info->green_size, info->green_shift) ||
	    !chan_ok(info->blue_size, info->blue_shift))
		return AX_FB_EINVAL;
	uint32_t r = chan_mask(info->red_size, info->red_shift);
	uint32_t g = chan_mask(info->green_size, info->green_shift);
	uint32_t b = chan_mask(info->blue_size, info->blue_shift);
	if ((r & g) || (r & b) || (g & b))
		return AX_FB_EINVAL;
	fb->info = *info;
	fb->stride = info->pitch / 4;
	return AX_FB_OK;
}

static uint32_t pack_chan(uint32_t v8, uint8_t size, uint8_t shift)
{
	return (v8 >> (8 - size)) << shift;
}

uint32_t ax_fb_pack(const struct ax_fb *fb, uint32_t rgb)
{
	const struct ax_fb_info *i = &fb->info;
	return pack_chan((rgb >> 16) & 0xff, i->red_size, i->red_shift) |
	       pack_chan((rgb >> 8) & 0xff, i->green_size, i->green_shift) |
	       pack_chan(rgb & 0xff, i->blue_size, i->blue_shift);
}

static uint32_t unpack_chan(uint32_t px, uint8_t size, uint8_t shift)
{
	return ((px >> shift) & ((1u << size) - 1u)) << (8 - size);
}

uint32_t ax_fb_unpack(const struct ax_fb *fb, uint32_t px)
{
	const struct ax_fb_info *i = &fb->info;
	return (unpack_chan(px, i->red_size, i->red_shift) << 16) |
	       (unpack_chan(px, i->green_size, i->green_shift) << 8) |
	       unpack_chan(px, i->blue_size, i->blue_shift);
}

static volatile uint32_t *row(const struct ax_fb *fb, uint32_t y)
{
	return (volatile uint32_t *)fb->info.addr + (size_t)y * fb->stride;
}

void ax_fb_putpixel(struct ax_fb *fb, int32_t x, int32_t y, uint32_t rgb)
{
	if (x < 0 || y < 0 || (uint32_t)x >= fb->info.width || (uint32_t)y >= fb->info.height)
		return;
	row(fb, (uint32_t)y)[x] = ax_fb_pack(fb, rgb);
}

uint32_t ax_fb_getpixel(const struct ax_fb *fb, int32_t x, int32_t y)
{
	if (x < 0 || y < 0 || (uint32_t)x >= fb->info.width || (uint32_t)y >= fb->info.height)
		return 0;
	return ax_fb_unpack(fb, row(fb, (uint32_t)y)[x]);
}

/* Clip [pos, pos+len) to [0, limit). Returns 0 if empty. */
static int clip(int32_t pos, uint32_t len, uint32_t limit, uint32_t *start, uint32_t *skip, uint32_t *n)
{
	int64_t s = pos, e = (int64_t)pos + len;
	if (e <= 0 || s >= (int64_t)limit || !len)
		return 0;
	*skip = s < 0 ? (uint32_t)-s : 0;
	if (s < 0) s = 0;
	if (e > (int64_t)limit) e = limit;
	*start = (uint32_t)s;
	*n = (uint32_t)(e - s);
	return 1;
}

void ax_fb_fill_rect(struct ax_fb *fb, int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t rgb)
{
	uint32_t x0, y0, sx, sy, cw, ch;
	if (!clip(x, w, fb->info.width, &x0, &sx, &cw) ||
	    !clip(y, h, fb->info.height, &y0, &sy, &ch))
		return;
	uint32_t px = ax_fb_pack(fb, rgb);
	for (uint32_t j = 0; j < ch; j++) {
		volatile uint32_t *p = row(fb, y0 + j) + x0;
		for (uint32_t i = 0; i < cw; i++)
			p[i] = px;
	}
}

void ax_fb_xor_rect(struct ax_fb *fb, int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t m)
{
	uint32_t x0, y0, sx, sy, cw, ch;
	if (!clip(x, w, fb->info.width, &x0, &sx, &cw) ||
	    !clip(y, h, fb->info.height, &y0, &sy, &ch))
		return;
	for (uint32_t j = 0; j < ch; j++) {
		volatile uint32_t *p = row(fb, y0 + j) + x0;
		for (uint32_t i = 0; i < cw; i++)
			p[i] ^= m;
	}
}

void ax_fb_clear(struct ax_fb *fb, uint32_t rgb)
{
	ax_fb_fill_rect(fb, 0, 0, fb->info.width, fb->info.height, rgb);
}

void ax_fb_blit(struct ax_fb *fb, int32_t x, int32_t y, uint32_t w, uint32_t h,
		const uint32_t *src, uint32_t src_stride)
{
	uint32_t x0, y0, sx, sy, cw, ch;
	if (!src || src_stride < w ||
	    !clip(x, w, fb->info.width, &x0, &sx, &cw) ||
	    !clip(y, h, fb->info.height, &y0, &sy, &ch))
		return;
	for (uint32_t j = 0; j < ch; j++) {
		volatile uint32_t *d = row(fb, y0 + j) + x0;
		const uint32_t *s = src + (size_t)(sy + j) * src_stride + sx;
		for (uint32_t i = 0; i < cw; i++)
			d[i] = ax_fb_pack(fb, s[i]);
	}
}

void ax_fb_scroll_up(struct ax_fb *fb, uint32_t lines, uint32_t rgb)
{
	uint32_t h = fb->info.height, w = fb->info.width;
	if (!lines)
		return;
	if (lines >= h) {
		ax_fb_clear(fb, rgb);
		return;
	}
	/* Top-to-bottom copy is safe for the overlapping upward move. */
	for (uint32_t y = 0; y + lines < h; y++) {
		volatile uint32_t *d = row(fb, y);
		const volatile uint32_t *s = row(fb, y + lines);
		for (uint32_t i = 0; i < w; i++)
			d[i] = s[i];
	}
	ax_fb_fill_rect(fb, 0, (int32_t)(h - lines), w, lines, rgb);
}
