/* SPDX-License-Identifier: GPL-3.0-only */
/* Axiovarn framebuffer driver interface (T007, L03-W03).
 *
 * Works on any 32 bits-per-pixel layout described by channel size/shift
 * (Limine framebuffer fields map 1:1). Colors passed to the API are logical
 * 0x00RRGGBB; they are packed to the native layout internally.
 * Freestanding: needs only <stdint.h> and <stddef.h>, no libc.
 * Allocation free and lock free: safe to call from a panic path (e.g. emergency console write).
 * The caller (boot code) guarantees pitch*height bytes are mapped at addr; this is not checkable here.
 * Not thread safe; callers (console core) serialize access.
 */
#ifndef AX_FB_H
#define AX_FB_H

#include <stddef.h>
#include <stdint.h>

/* Filled by the boot code from the boot protocol (Limine: address, width,
 * height, pitch, bpp, red/green/blue_mask_size and _mask_shift). */
struct ax_fb_info {
	void *addr;		/* virtual address of pixel (0,0) */
	uint32_t width;		/* pixels */
	uint32_t height;	/* pixels */
	uint32_t pitch;		/* bytes per scanline, multiple of 4 */
	uint16_t bpp;		/* must be 32 */
	uint8_t red_size, red_shift;
	uint8_t green_size, green_shift;
	uint8_t blue_size, blue_shift;
};

struct ax_fb {
	struct ax_fb_info info;
	uint32_t stride;	/* pitch / 4, in pixels */
};

#define AX_FB_OK	0
#define AX_FB_EINVAL	(-1)	/* null/misaligned address, zero size, bad pitch, bad masks */
#define AX_FB_EUNSUPP	(-2)	/* bpp other than 32 */

/* Validate info and initialise fb. Does not touch pixel memory. */
int ax_fb_init(struct ax_fb *fb, const struct ax_fb_info *info);

/* Convert logical 0x00RRGGBB to the native pixel value. */
uint32_t ax_fb_pack(const struct ax_fb *fb, uint32_t rgb);
/* Convert a native pixel value back to 0x00RRGGBB (low bits of narrow channels are 0). */
uint32_t ax_fb_unpack(const struct ax_fb *fb, uint32_t pixel);

/* All drawing is clipped to the framebuffer; out-of-range is silently ignored. */
void ax_fb_putpixel(struct ax_fb *fb, int32_t x, int32_t y, uint32_t rgb);
uint32_t ax_fb_getpixel(const struct ax_fb *fb, int32_t x, int32_t y);	/* 0 if out of range */
void ax_fb_fill_rect(struct ax_fb *fb, int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t rgb);
void ax_fb_clear(struct ax_fb *fb, uint32_t rgb);
/* XOR a rectangle with a NATIVE (already packed) mask. Applying the same mask twice
 * restores the pixels exactly; used for cursors. */
void ax_fb_xor_rect(struct ax_fb *fb, int32_t x, int32_t y, uint32_t w, uint32_t h, uint32_t native_mask);

/* Copy a w*h block of logical 0x00RRGGBB pixels (src_stride in pixels) to (x,y). */
void ax_fb_blit(struct ax_fb *fb, int32_t x, int32_t y, uint32_t w, uint32_t h,
		const uint32_t *src, uint32_t src_stride);

/* Move the picture up by `lines` scanlines and fill the vacated bottom with rgb.
 * lines >= height just clears. Padding bytes at the end of each scanline are untouched. */
void ax_fb_scroll_up(struct ax_fb *fb, uint32_t lines, uint32_t rgb);

#endif /* AX_FB_H */
