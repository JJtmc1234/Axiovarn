/* SPDX-License-Identifier: GPL-3.0-only */
/* Scancode set 1 / set 2 decoder. Pure logic, no I/O. */
#include <ax/kbd.h>

#define K(n) AX_KEY_##n

static const uint8_t set1_base[0x59] = {
	[0x01] = K(ESC), K(1), K(2), K(3), K(4), K(5), K(6), K(7), K(8), K(9),
	K(0), K(MINUS), K(EQUAL), K(BACKSPACE), K(TAB),		/* 0x01-0x0F */
	K(Q), K(W), K(E), K(R), K(T), K(Y), K(U), K(I), K(O), K(P),
	K(LBRACKET), K(RBRACKET), K(ENTER), K(LCTRL),		/* 0x10-0x1D */
	K(A), K(S), K(D), K(F), K(G), K(H), K(J), K(K), K(L),
	K(SEMICOLON), K(APOSTROPHE), K(GRAVE), K(LSHIFT), K(BACKSLASH),
	K(Z), K(X), K(C), K(V), K(B), K(N), K(M),		/* 0x1E-0x32 */
	K(COMMA), K(DOT), K(SLASH), K(RSHIFT), K(KP_STAR), K(LALT),
	K(SPACE), K(CAPSLOCK),					/* 0x33-0x3A */
	K(F1), K(F2), K(F3), K(F4), K(F5), K(F6), K(F7), K(F8), K(F9),
	K(F10), K(NUMLOCK), K(SCROLLLOCK),			/* 0x3B-0x46 */
	K(KP_7), K(KP_8), K(KP_9), K(KP_MINUS), K(KP_4), K(KP_5), K(KP_6),
	K(KP_PLUS), K(KP_1), K(KP_2), K(KP_3), K(KP_0), K(KP_DOT), /* 0x47-0x53 */
	[0x56] = K(ISO), K(F11), K(F12),
};

static const uint8_t set1_ext[0x60] = {
	[0x1C] = K(KP_ENTER), [0x1D] = K(RCTRL), [0x35] = K(KP_SLASH),
	[0x38] = K(RALT), [0x47] = K(HOME), [0x48] = K(UP), [0x49] = K(PGUP),
	[0x4B] = K(LEFT), [0x4D] = K(RIGHT), [0x4F] = K(END), [0x50] = K(DOWN),
	[0x51] = K(PGDN), [0x52] = K(INSERT), [0x53] = K(DELETE),
	[0x5B] = K(LGUI), [0x5C] = K(RGUI), [0x5D] = K(MENU),
};

static const uint8_t set2_base[0x84] = {
	[0x01] = K(F9), [0x03] = K(F5), K(F3), K(F1), K(F2), K(F12),
	[0x09] = K(F10), K(F8), K(F6), K(F4), K(TAB), K(GRAVE),
	[0x11] = K(LALT), K(LSHIFT), [0x14] = K(LCTRL), K(Q), K(1),
	[0x1A] = K(Z), K(S), K(A), K(W), K(2),
	[0x21] = K(C), K(X), K(D), K(E), K(4), K(3),
	[0x29] = K(SPACE), K(V), K(F), K(T), K(R), K(5),
	[0x31] = K(N), K(B), K(H), K(G), K(Y), K(6),
	[0x3A] = K(M), K(J), K(U), K(7), K(8),
	[0x41] = K(COMMA), K(K), K(I), K(O), K(0), K(9),
	[0x49] = K(DOT), K(SLASH), K(L), K(SEMICOLON), K(P), K(MINUS),
	[0x52] = K(APOSTROPHE), [0x54] = K(LBRACKET), K(EQUAL),
	[0x58] = K(CAPSLOCK), K(RSHIFT), K(ENTER), K(RBRACKET),
	[0x5D] = K(BACKSLASH), [0x61] = K(ISO), [0x66] = K(BACKSPACE),
	[0x69] = K(KP_1), [0x6B] = K(KP_4), [0x6C] = K(KP_7),
	[0x70] = K(KP_0), K(KP_DOT), K(KP_2), K(KP_5), K(KP_6), K(KP_8),
	K(ESC), K(NUMLOCK), K(F11), K(KP_PLUS), K(KP_3), K(KP_MINUS),
	K(KP_STAR), K(KP_9), K(SCROLLLOCK), [0x83] = K(F7),
};

static const uint8_t set2_ext[0x7E] = {
	[0x11] = K(RALT), [0x14] = K(RCTRL), [0x1F] = K(LGUI),
	[0x27] = K(RGUI), [0x2F] = K(MENU), [0x4A] = K(KP_SLASH),
	[0x5A] = K(KP_ENTER), [0x69] = K(END), [0x6B] = K(LEFT),
	[0x6C] = K(HOME), [0x70] = K(INSERT), [0x71] = K(DELETE),
	[0x72] = K(DOWN), [0x74] = K(RIGHT), [0x75] = K(UP),
	[0x7A] = K(PGDN), [0x7D] = K(PGUP),
};

enum { ST_IDLE, ST_E0, ST_F0, ST_E0_F0, ST_SKIP };

void ax_kbd_decoder_init(struct ax_kbd_decoder *d, enum ax_scanset set)
{
	d->set = (uint8_t)set;
	d->state = ST_IDLE;
	d->skip = 0;
}

static bool emit(struct ax_key_event *ev, uint8_t key, bool pressed)
{
	if (key == AX_KEY_NONE)
		return false;
	ev->key = key;
	ev->pressed = pressed;
	return true;
}

static bool feed1(struct ax_kbd_decoder *d, uint8_t b, struct ax_key_event *ev)
{
	if (d->state == ST_SKIP) {
		if (--d->skip == 0)
			d->state = ST_IDLE;
		return false;
	}
	if (d->state == ST_IDLE && b == 0xE0) { d->state = ST_E0; return false; }
	if (d->state == ST_IDLE && b == 0xE1) {	/* Pause: 5 more bytes */
		d->state = ST_SKIP; d->skip = 5; return false;
	}
	bool ext = d->state == ST_E0;
	d->state = ST_IDLE;
	bool pressed = !(b & 0x80);
	uint8_t code = b & 0x7F;
	if (ext)
		return code < sizeof set1_ext && emit(ev, set1_ext[code], pressed);
	return code < sizeof set1_base && emit(ev, set1_base[code], pressed);
}

static bool feed2(struct ax_kbd_decoder *d, uint8_t b, struct ax_key_event *ev)
{
	if (d->state == ST_SKIP) {
		if (--d->skip == 0)
			d->state = ST_IDLE;
		return false;
	}
	switch (d->state) {
	case ST_IDLE:
		if (b == 0xE0) { d->state = ST_E0; return false; }
		if (b == 0xE1) { d->state = ST_SKIP; d->skip = 7; return false; }
		if (b == 0xF0) { d->state = ST_F0; return false; }
		return b < sizeof set2_base && emit(ev, set2_base[b], true);
	case ST_E0:
		if (b == 0xF0) { d->state = ST_E0_F0; return false; }
		d->state = ST_IDLE;
		return b < sizeof set2_ext && emit(ev, set2_ext[b], true);
	case ST_F0:
		d->state = ST_IDLE;
		return b < sizeof set2_base && emit(ev, set2_base[b], false);
	default: /* ST_E0_F0 */
		d->state = ST_IDLE;
		return b < sizeof set2_ext && emit(ev, set2_ext[b], false);
	}
}

bool ax_kbd_decoder_feed(struct ax_kbd_decoder *d, uint8_t byte,
			 struct ax_key_event *ev)
{
	/* Device replies, never scancodes in either set at idle: ACK, resend,
	 * BAT pass, error/overrun. 0xAA is also set-1 break of LShift (0x2A):
	 * only treated as BAT in set 2 where it is not a valid code. */
	if (d->state == ST_IDLE &&
	    (byte == 0xFA || byte == 0xFE || byte == 0xFD || byte == 0x00 ||
	     (d->set == AX_SCANSET_2 && (byte == 0xAA || byte == 0xFF))))
		return false;
	return d->set == AX_SCANSET_1 ? feed1(d, byte, ev) : feed2(d, byte, ev);
}
