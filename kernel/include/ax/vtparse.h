/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/vtparse.h - ANSI/VT100 escape sequence parser (pure C, no kernel deps).
 *
 * Feed bytes one at a time with ax_vt_feed(). The parser is based on Paul
 * Williams' published DEC-compatible ANSI parser state diagram
 * (https://vt100.net/emu/dec_ansi_parser). The state layout follows that
 * diagram, simplified (all string types share one ignored state); the code is
 * original and no code was copied from it.
 * It never allocates, never blocks and never fails: any
 * malformed sequence is discarded and parsing resumes in a known state.
 *
 * Handled: C0 controls, CSI cursor movement (A B C D E F G d H f), erase
 * (J K), SGR (m) with 16/256/truecolor, save/restore cursor (ESC 7/8, CSI s/u),
 * DEC private modes h/l (reported, not interpreted), ESC c (reset).
 * OSC/DCS/APC/PM/SOS strings are consumed and ignored.
 * 8-bit C1 controls are NOT interpreted: bytes >= 0x80 are passed to print()
 * so a UTF-8 layer above or below (see UTF-8 decoding unit) is not disturbed.
 * All cursor coordinates passed to callbacks are 0-based.
 */
#ifndef AX_VTPARSE_H
#define AX_VTPARSE_H

#include <stdint.h>
#include <stddef.h>

#define AX_VT_MAX_PARAMS 16
#define AX_VT_PARAM_MAX  65535  /* larger values are clamped */

enum ax_vt_color_kind { AX_VT_COLOR_DEFAULT = 0, AX_VT_COLOR_INDEXED, AX_VT_COLOR_RGB };

struct ax_vt_color {
    uint8_t  kind;   /* enum ax_vt_color_kind */
    uint8_t  index;  /* INDEXED: 0-15 standard/bright, 16-255 palette */
    uint8_t  r, g, b; /* RGB */
};

#define AX_VT_BOLD      0x01
#define AX_VT_DIM       0x02
#define AX_VT_ITALIC    0x04
#define AX_VT_UNDERLINE 0x08
#define AX_VT_BLINK     0x10
#define AX_VT_REVERSE   0x20
#define AX_VT_HIDDEN    0x40
#define AX_VT_STRIKE    0x80

struct ax_vt_attr {
    struct ax_vt_color fg, bg;
    uint8_t flags;   /* AX_VT_* */
};

enum ax_vt_move {
    AX_VT_UP, AX_VT_DOWN, AX_VT_FORWARD, AX_VT_BACK, /* relative by n >= 1 */
    AX_VT_NEXT_LINE, AX_VT_PREV_LINE,                /* relative rows, column -> 0 */
    AX_VT_COLUMN, AX_VT_ROW                          /* absolute, 0-based */
};

/* All callbacks are optional (NULL = ignore). */
struct ax_vt_ops {
    void (*print)(void *ctx, uint8_t c);                    /* printable byte (0x20-0x7E, >= 0x80) */
    void (*execute)(void *ctx, uint8_t c);                  /* C0 control: BEL BS HT LF VT FF CR etc */
    void (*cursor_move)(void *ctx, enum ax_vt_move m, int n);
    void (*cursor_pos)(void *ctx, int row, int col);        /* CUP/HVP, 0-based */
    void (*erase_display)(void *ctx, int mode);             /* 0 to end, 1 to start, 2 all, 3 all+scrollback */
    void (*erase_line)(void *ctx, int mode);                /* 0 to end, 1 to start, 2 whole line */
    void (*sgr)(void *ctx, const struct ax_vt_attr *attr);  /* full current attributes after each SGR */
    void (*save_cursor)(void *ctx);                         /* ESC 7 or CSI s */
    void (*restore_cursor)(void *ctx);                      /* ESC 8 or CSI u */
    void (*mode)(void *ctx, int priv, int num, int on);     /* CSI [?] n h / l, one call per param */
    void (*reset)(void *ctx);                               /* ESC c; attributes are reset too */
};

enum ax_vt_state {
    AX_VT_GROUND, AX_VT_ESCAPE, AX_VT_ESC_INTERMEDIATE, AX_VT_CSI_ENTRY,
    AX_VT_CSI_PARAM, AX_VT_CSI_INTERMEDIATE, AX_VT_CSI_IGNORE,
    AX_VT_STRING,      /* OSC/DCS/APC/PM/SOS payload, ignored */
    AX_VT_STRING_ESC   /* ESC seen inside a string (waiting for '\' of ST) */
};

struct ax_vt {
    const struct ax_vt_ops *ops;
    void *ctx;
    uint8_t state;
    uint8_t osc;        /* in string state: 1 if OSC (BEL terminates) */
    uint8_t priv;       /* private marker byte or 0 */
    uint8_t nint;       /* intermediates seen */
    uint8_t overflow;   /* too many params or bad syntax: dispatch is skipped */
    uint8_t have_param; /* digits seen for the current param */
    int nparams;
    int cur;            /* value of param being built */
    int params[AX_VT_MAX_PARAMS]; /* -1 = omitted */
    struct ax_vt_attr attr, saved_attr;
    uint8_t saved_valid;
    unsigned long ignored; /* count of discarded malformed/unsupported sequences */
};

void ax_vt_init(struct ax_vt *vt, const struct ax_vt_ops *ops, void *ctx);
void ax_vt_feed(struct ax_vt *vt, uint8_t byte);
void ax_vt_feed_buf(struct ax_vt *vt, const void *buf, size_t len);
/* Drop any partial sequence and return to ground. Attributes are kept. */
void ax_vt_abort(struct ax_vt *vt);
/* Current parser attributes (what the last sgr() callback reported). */
const struct ax_vt_attr *ax_vt_attr(const struct ax_vt *vt);

#endif
