/* SPDX-License-Identifier: GPL-3.0-only */
#include <ax/font.h>
#include <stddef.h>

const unsigned char *ax_font_glyph(uint32_t cp)
{
    if (cp > 0xFF)
        cp = '?';
    return ax_font8x16_data[cp];
}

void ax_font_draw(ax_font_plot_fn plot, void *ctx, int x, int y,
                  uint32_t cp, uint32_t fg, uint32_t bg)
{
    const unsigned char *g = ax_font_glyph(cp);
    for (int r = 0; r < AX_FONT_H; r++)
        for (int c = 0; c < AX_FONT_W; c++)
            plot(ctx, x + c, y + r, (g[r] & (0x80u >> c)) ? fg : bg);
}

void ax_font_draw32(void *base, uint32_t pitch, int x, int y,
                    uint32_t cp, uint32_t fg, uint32_t bg)
{
    const unsigned char *g = ax_font_glyph(cp);
    for (int r = 0; r < AX_FONT_H; r++) {
        uint32_t *row = (uint32_t *)((unsigned char *)base +
                                     (size_t)(y + r) * pitch) + x;
        for (int c = 0; c < AX_FONT_W; c++)
            row[c] = (g[r] & (0x80u >> c)) ? fg : bg;
    }
}
