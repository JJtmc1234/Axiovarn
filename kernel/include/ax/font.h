/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef AX_FONT_HDR_H
#define AX_FONT_HDR_H
/* 8x16 bitmap font and glyph renderer. Latin-1 (0x00-0xFF) indexed by code
 * point. Row 0 is the top; bit 7 of each row byte is the leftmost pixel. */
#include <stdint.h>

#define AX_FONT_W 8
#define AX_FONT_H 16

extern const unsigned char ax_font8x16_data[256][16];

/* Returns the 16 row bytes for a Latin-1 code point (never NULL). */
const unsigned char *ax_font_glyph(uint32_t cp);

/* Pixel sink: plots one 0x00RRGGBB pixel. Supplied by the framebuffer
 * driver (fb.h) adapter; keeps this unit independent of fb layout. */
typedef void (*ax_font_plot_fn)(void *ctx, int x, int y, uint32_t rgb);

/* Draw glyph cp at pixel (x,y) top-left with fg/bg. Code points above 0xFF
 * draw '?'. Every one of the 8x16 pixels is written (opaque background). */
void ax_font_draw(ax_font_plot_fn plot, void *ctx, int x, int y,
                  uint32_t cp, uint32_t fg, uint32_t bg);

/* Fast path for 32bpp linear framebuffers: base is the byte address of
 * pixel (0,0), pitch in bytes. Writes 0x00RRGGBB-style words as given. */
void ax_font_draw32(void *base, uint32_t pitch, int x, int y,
                    uint32_t cp, uint32_t fg, uint32_t bg);
#endif
