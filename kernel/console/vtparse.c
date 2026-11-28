// SPDX-License-Identifier: GPL-3.0-only
/* ANSI/VT100 escape sequence parser. See ax/vtparse.h. Pure C, freestanding. */
#include <ax/vtparse.h>

static void attr_reset(struct ax_vt_attr *a)
{
    a->fg.kind = a->bg.kind = AX_VT_COLOR_DEFAULT;
    a->fg.index = a->bg.index = 0;
    a->fg.r = a->fg.g = a->fg.b = 0;
    a->bg.r = a->bg.g = a->bg.b = 0;
    a->flags = 0;
}

void ax_vt_abort(struct ax_vt *vt)
{
    vt->state = AX_VT_GROUND;
    vt->osc = vt->priv = vt->nint = vt->overflow = vt->have_param = 0;
    vt->nparams = 0;
    vt->cur = 0;
}

void ax_vt_init(struct ax_vt *vt, const struct ax_vt_ops *ops, void *ctx)
{
    vt->ops = ops;
    vt->ctx = ctx;
    attr_reset(&vt->attr);
    attr_reset(&vt->saved_attr);
    vt->saved_valid = 0;
    vt->ignored = 0;
    ax_vt_abort(vt);
}

const struct ax_vt_attr *ax_vt_attr(const struct ax_vt *vt) { return &vt->attr; }

static void clear_seq(struct ax_vt *vt)
{
    vt->priv = vt->nint = vt->overflow = vt->have_param = 0;
    vt->nparams = 0;
    vt->cur = 0;
}

static void push_param(struct ax_vt *vt)
{
    if (vt->nparams >= AX_VT_MAX_PARAMS) {
        vt->overflow = 1;
        return;
    }
    vt->params[vt->nparams++] = vt->have_param ? vt->cur : -1;
    vt->have_param = 0;
    vt->cur = 0;
}

/* Parameter i with a default for omitted/missing. */
static int param(const struct ax_vt *vt, int i, int def)
{
    if (i >= vt->nparams || vt->params[i] < 0)
        return def;
    return vt->params[i];
}

/* Parameter used as a count: omitted or 0 means 1. */
static int count(const struct ax_vt *vt, int i)
{
    int v = param(vt, i, 1);
    return v < 1 ? 1 : v;
}

static void set_indexed(struct ax_vt_color *c, int idx)
{
    c->kind = AX_VT_COLOR_INDEXED;
    c->index = (uint8_t)idx;
}

/* Parses extended color at params[i] == 38/48. Returns index of last
 * consumed param. On malformed input nothing is applied and all remaining
 * params are consumed (matches xterm: garbage after a bad 38/48 is dropped). */
static int ext_color(struct ax_vt *vt, int i, struct ax_vt_color *c)
{
    int n = vt->nparams;
    int mode = (i + 1 < n) ? vt->params[i + 1] : -1;

    if (mode == 5) {
        if (i + 2 < n && vt->params[i + 2] >= 0 && vt->params[i + 2] <= 255)
            set_indexed(c, vt->params[i + 2]);
        else
            vt->ignored++;
        return (i + 2 < n) ? i + 2 : n - 1;
    }
    if (mode == 2) {
        if (i + 4 < n && vt->params[i + 2] >= 0 && vt->params[i + 2] <= 255 &&
            vt->params[i + 3] >= 0 && vt->params[i + 3] <= 255 &&
            vt->params[i + 4] >= 0 && vt->params[i + 4] <= 255) {
            c->kind = AX_VT_COLOR_RGB;
            c->r = (uint8_t)vt->params[i + 2];
            c->g = (uint8_t)vt->params[i + 3];
            c->b = (uint8_t)vt->params[i + 4];
            return i + 4;
        }
        vt->ignored++;
        return n - 1;
    }
    vt->ignored++;
    return n - 1;
}

static void do_sgr(struct ax_vt *vt)
{
    int i;

    if (vt->nparams == 0) {
        attr_reset(&vt->attr);
    } else {
        for (i = 0; i < vt->nparams; i++) {
            int p = vt->params[i] < 0 ? 0 : vt->params[i];
            struct ax_vt_attr *a = &vt->attr;

            if (p == 0) attr_reset(a);
            else if (p == 1) a->flags |= AX_VT_BOLD;
            else if (p == 2) a->flags |= AX_VT_DIM;
            else if (p == 3) a->flags |= AX_VT_ITALIC;
            else if (p == 4 || p == 21) a->flags |= AX_VT_UNDERLINE;
            else if (p == 5 || p == 6) a->flags |= AX_VT_BLINK;
            else if (p == 7) a->flags |= AX_VT_REVERSE;
            else if (p == 8) a->flags |= AX_VT_HIDDEN;
            else if (p == 9) a->flags |= AX_VT_STRIKE;
            else if (p == 22) a->flags &= (uint8_t)~(AX_VT_BOLD | AX_VT_DIM);
            else if (p == 23) a->flags &= (uint8_t)~AX_VT_ITALIC;
            else if (p == 24) a->flags &= (uint8_t)~AX_VT_UNDERLINE;
            else if (p == 25) a->flags &= (uint8_t)~AX_VT_BLINK;
            else if (p == 27) a->flags &= (uint8_t)~AX_VT_REVERSE;
            else if (p == 28) a->flags &= (uint8_t)~AX_VT_HIDDEN;
            else if (p == 29) a->flags &= (uint8_t)~AX_VT_STRIKE;
            else if (p >= 30 && p <= 37) set_indexed(&a->fg, p - 30);
            else if (p == 38) i = ext_color(vt, i, &a->fg);
            else if (p == 39) a->fg.kind = AX_VT_COLOR_DEFAULT;
            else if (p >= 40 && p <= 47) set_indexed(&a->bg, p - 40);
            else if (p == 48) i = ext_color(vt, i, &a->bg);
            else if (p == 49) a->bg.kind = AX_VT_COLOR_DEFAULT;
            else if (p >= 90 && p <= 97) set_indexed(&a->fg, p - 90 + 8);
            else if (p >= 100 && p <= 107) set_indexed(&a->bg, p - 100 + 8);
            else vt->ignored++; /* unsupported attribute: skip just this one */
        }
    }
    if (vt->ops->sgr)
        vt->ops->sgr(vt->ctx, &vt->attr);
}

static void csi_dispatch(struct ax_vt *vt, uint8_t final)
{
    const struct ax_vt_ops *o = vt->ops;
    void *c = vt->ctx;
    int i;

    if (vt->overflow || vt->nint) {
        vt->ignored++;
        return;
    }
    if (vt->priv) {
        /* only DEC private mode set/reset is understood */
        if (vt->priv == '?' && (final == 'h' || final == 'l')) {
            for (i = 0; i < vt->nparams; i++)
                if (vt->params[i] >= 0 && o->mode)
                    o->mode(c, 1, vt->params[i], final == 'h');
        } else {
            vt->ignored++;
        }
        return;
    }
    switch (final) {
    case 'A': if (o->cursor_move) o->cursor_move(c, AX_VT_UP, count(vt, 0)); break;
    case 'B': if (o->cursor_move) o->cursor_move(c, AX_VT_DOWN, count(vt, 0)); break;
    case 'C': if (o->cursor_move) o->cursor_move(c, AX_VT_FORWARD, count(vt, 0)); break;
    case 'D': if (o->cursor_move) o->cursor_move(c, AX_VT_BACK, count(vt, 0)); break;
    case 'E': if (o->cursor_move) o->cursor_move(c, AX_VT_NEXT_LINE, count(vt, 0)); break;
    case 'F': if (o->cursor_move) o->cursor_move(c, AX_VT_PREV_LINE, count(vt, 0)); break;
    case 'G': if (o->cursor_move) o->cursor_move(c, AX_VT_COLUMN, count(vt, 0) - 1); break;
    case 'd': if (o->cursor_move) o->cursor_move(c, AX_VT_ROW, count(vt, 0) - 1); break;
    case 'H':
    case 'f':
        if (o->cursor_pos)
            o->cursor_pos(c, count(vt, 0) - 1, count(vt, 1) - 1);
        break;
    case 'J':
    case 'K': {
        int m = param(vt, 0, 0);
        int max = final == 'J' ? 3 : 2;
        if (m < 0 || m > max) { vt->ignored++; break; }
        if (final == 'J') { if (o->erase_display) o->erase_display(c, m); }
        else if (o->erase_line) o->erase_line(c, m);
        break;
    }
    case 'm': do_sgr(vt); break;
    case 's': if (o->save_cursor) o->save_cursor(c); break;
    case 'u': if (o->restore_cursor) o->restore_cursor(c); break;
    case 'h':
    case 'l':
        for (i = 0; i < vt->nparams; i++)
            if (vt->params[i] >= 0 && o->mode)
                o->mode(c, 0, vt->params[i], final == 'h');
        break;
    default: vt->ignored++; break;
    }
}

static void esc_dispatch(struct ax_vt *vt, uint8_t final)
{
    if (vt->nint) { vt->ignored++; return; }
    switch (final) {
    case '7':
        vt->saved_attr = vt->attr;
        vt->saved_valid = 1;
        if (vt->ops->save_cursor) vt->ops->save_cursor(vt->ctx);
        break;
    case '8':
        if (vt->saved_valid) {
            vt->attr = vt->saved_attr;
            if (vt->ops->sgr) vt->ops->sgr(vt->ctx, &vt->attr);
        }
        if (vt->ops->restore_cursor) vt->ops->restore_cursor(vt->ctx);
        break;
    case 'c':
        attr_reset(&vt->attr);
        vt->saved_valid = 0;
        if (vt->ops->reset) vt->ops->reset(vt->ctx);
        break;
    default: vt->ignored++; break; /* includes ESC \ (stray ST) */
    }
}

void ax_vt_feed(struct ax_vt *vt, uint8_t b)
{
    const struct ax_vt_ops *o = vt->ops;

    /* Transitions valid in every state. */
    if (b == 0x18 || b == 0x1A) {           /* CAN, SUB: cancel sequence */
        if (vt->state != AX_VT_GROUND)
            vt->ignored++;
        ax_vt_abort(vt);
        return;
    }
    if (b == 0x1B) {                        /* ESC */
        if (vt->state == AX_VT_STRING) {
            vt->state = AX_VT_STRING_ESC;
            return;
        }
        if (vt->state != AX_VT_GROUND && vt->state != AX_VT_ESCAPE)
            vt->ignored++;                  /* interrupted sequence */
        clear_seq(vt);
        vt->osc = 0;
        vt->state = AX_VT_ESCAPE;
        return;
    }

    switch (vt->state) {
    case AX_VT_STRING:
        if (b == 0x07 && vt->osc)           /* BEL terminates OSC (xterm) */
            ax_vt_abort(vt);
        return;                             /* payload dropped */
    case AX_VT_STRING_ESC:
        if (b == '\\') { ax_vt_abort(vt); return; }  /* ST */
        /* ESC followed by something else inside a string: new escape */
        clear_seq(vt);
        vt->osc = 0;
        vt->state = AX_VT_ESCAPE;
        /* fall through to reprocess byte as escape */
        break;
    default:
        break;
    }

    /* C0 controls execute in every non-string state without disturbing it. */
    if (b < 0x20 || b == 0x7F) {
        if (b == 0x7F) return;              /* DEL ignored */
        if (o->execute) o->execute(vt->ctx, b);
        return;
    }

    switch (vt->state) {
    case AX_VT_GROUND:
        if (o->print) o->print(vt->ctx, b);
        return;

    case AX_VT_ESCAPE:
        if (b == '[') { clear_seq(vt); vt->state = AX_VT_CSI_ENTRY; }
        else if (b == ']') { vt->osc = 1; vt->state = AX_VT_STRING; }
        else if (b == 'P' || b == 'X' || b == '^' || b == '_') { vt->osc = 0; vt->state = AX_VT_STRING; }
        else if (b >= 0x20 && b <= 0x2F) { vt->nint++; vt->state = AX_VT_ESC_INTERMEDIATE; }
        else if (b >= 0x30 && b <= 0x7E) { esc_dispatch(vt, b); ax_vt_abort(vt); }
        else { vt->ignored++; ax_vt_abort(vt); }   /* >= 0x80 */
        return;

    case AX_VT_ESC_INTERMEDIATE:
        if (b >= 0x20 && b <= 0x2F) { if (vt->nint < 255) vt->nint++; }
        else if (b >= 0x30 && b <= 0x7E) { esc_dispatch(vt, b); ax_vt_abort(vt); }
        else { vt->ignored++; ax_vt_abort(vt); }
        return;

    case AX_VT_CSI_ENTRY:
    case AX_VT_CSI_PARAM:
        if (b >= '0' && b <= '9') {
            if (vt->state == AX_VT_CSI_ENTRY) vt->state = AX_VT_CSI_PARAM;
            vt->have_param = 1;
            if (vt->cur < AX_VT_PARAM_MAX)
                vt->cur = vt->cur * 10 + (b - '0');
            if (vt->cur > AX_VT_PARAM_MAX) vt->cur = AX_VT_PARAM_MAX;
        } else if (b == ';') {
            vt->state = AX_VT_CSI_PARAM;
            push_param(vt);
        } else if (b >= '<' && b <= '?') {
            if (vt->state == AX_VT_CSI_ENTRY) { vt->priv = b; vt->state = AX_VT_CSI_PARAM; }
            else { vt->overflow = 1; vt->state = AX_VT_CSI_IGNORE; }  /* marker mid-params */
        } else if (b == ':') {
            vt->overflow = 1; vt->state = AX_VT_CSI_IGNORE;  /* sub-params unsupported */
        } else if (b >= 0x20 && b <= 0x2F) {
            vt->nint = 1; vt->state = AX_VT_CSI_INTERMEDIATE;
        } else if (b >= 0x40 && b <= 0x7E) {
            if (vt->have_param || vt->nparams > 0) push_param(vt);
            csi_dispatch(vt, b);
            ax_vt_abort(vt);
        } else {
            vt->ignored++; ax_vt_abort(vt);   /* >= 0x80: abort, drop byte */
        }
        return;

    case AX_VT_CSI_INTERMEDIATE:
        if (b >= 0x20 && b <= 0x2F) { if (vt->nint < 255) vt->nint++; }
        else if (b >= 0x30 && b <= 0x3F) { vt->state = AX_VT_CSI_IGNORE; }
        else if (b >= 0x40 && b <= 0x7E) { vt->ignored++; ax_vt_abort(vt); }
        else { vt->ignored++; ax_vt_abort(vt); }
        return;

    case AX_VT_CSI_IGNORE:
        if (b >= 0x40 && b <= 0x7E) { vt->ignored++; ax_vt_abort(vt); }
        else if (b >= 0x80) { vt->ignored++; ax_vt_abort(vt); }
        return;

    default:
        ax_vt_abort(vt);
        return;
    }
}

void ax_vt_feed_buf(struct ax_vt *vt, const void *buf, size_t len)
{
    const uint8_t *p = buf;
    while (len--)
        ax_vt_feed(vt, *p++);
}
