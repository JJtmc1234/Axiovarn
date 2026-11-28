/* SPDX-License-Identifier: GPL-3.0-only */
/* Key events -> bytes. Pure logic, no I/O. */
#include <ax/kbd.h>

void ax_kbd_init(struct ax_kbd *kb, const struct ax_keymap *map)
{
	kb->map = map;
	kb->mods = 0;
	kb->leds = 0;
	kb->leds_dirty = false;
}

static size_t put(uint8_t *o, size_t n, uint8_t c) { o[n] = c; return n + 1; }

static size_t put_num(uint8_t *o, size_t n, unsigned v)
{
	if (v >= 10)
		n = put(o, n, (uint8_t)('0' + v / 10));
	return put(o, n, (uint8_t)('0' + v % 10));
}

/* xterm modifier parameter: 1 + shift + 2*alt + 4*ctrl */
static unsigned modparam(uint8_t m)
{
	return 1u + ((m & (AX_KBD_MOD_LSHIFT | AX_KBD_MOD_RSHIFT)) ? 1u : 0u) +
	       ((m & (AX_KBD_MOD_LALT | AX_KBD_MOD_RALT)) ? 2u : 0u) +
	       ((m & (AX_KBD_MOD_LCTRL | AX_KBD_MOD_RCTRL)) ? 4u : 0u);
}

/* CSI/SS3 style sequences. final: letter or '~'; num: 0 for none. */
static size_t seq(uint8_t *o, unsigned mp, unsigned num, uint8_t final, bool ss3)
{
	size_t n = put(o, 0, 0x1b);
	if (mp == 1 && ss3 && num == 0) {
		n = put(o, n, 'O');
		return put(o, n, final);
	}
	n = put(o, n, '[');
	if (num)
		n = put_num(o, n, num);
	if (mp != 1) {
		if (!num)
			n = put(o, n, '1');
		n = put(o, n, ';');
		n = put_num(o, n, mp);
	}
	return put(o, n, final);
}

static uint8_t modbit(uint8_t key)
{
	switch (key) {
	case AX_KEY_LSHIFT: return AX_KBD_MOD_LSHIFT;
	case AX_KEY_RSHIFT: return AX_KBD_MOD_RSHIFT;
	case AX_KEY_LCTRL:  return AX_KBD_MOD_LCTRL;
	case AX_KEY_RCTRL:  return AX_KBD_MOD_RCTRL;
	case AX_KEY_LALT:   return AX_KBD_MOD_LALT;
	case AX_KEY_RALT:   return AX_KBD_MOD_RALT;
	default: return 0;
	}
}

static bool is_letter(uint8_t c) { return (c | 0x20) >= 'a' && (c | 0x20) <= 'z'; }

size_t ax_kbd_translate(struct ax_kbd *kb, const struct ax_key_event *ev,
			uint8_t *out, size_t cap)
{
	uint8_t key = ev->key;
	uint8_t mb = modbit(key);

	if (cap < AX_KBD_MAX_SEQ || key >= AX_KEY_COUNT)
		return 0;
	if (mb) {
		if (ev->pressed) kb->mods |= mb; else kb->mods &= (uint8_t)~mb;
		return 0;
	}
	if (!ev->pressed)
		return 0;

	uint8_t m = kb->mods;
	bool shift = m & (AX_KBD_MOD_LSHIFT | AX_KBD_MOD_RSHIFT);
	bool ctrl = m & (AX_KBD_MOD_LCTRL | AX_KBD_MOD_RCTRL);
	bool altgr = (m & AX_KBD_MOD_RALT) && kb->map->altgr;
	bool alt = (m & (AX_KBD_MOD_LALT | AX_KBD_MOD_RALT)) && !altgr;
	/* AltGr must not count as Alt/modifier in escape sequences */
	uint8_t seqmods = altgr ? (uint8_t)(m & ~AX_KBD_MOD_RALT) : m;
	unsigned mp = modparam(seqmods);

	switch (key) {
	case AX_KEY_CAPSLOCK: kb->leds ^= AX_KBD_LED_CAPS; kb->leds_dirty = true; return 0;
	case AX_KEY_NUMLOCK: kb->leds ^= AX_KBD_LED_NUM; kb->leds_dirty = true; return 0;
	case AX_KEY_SCROLLLOCK: kb->leds ^= AX_KBD_LED_SCROLL; kb->leds_dirty = true; return 0;
	case AX_KEY_LGUI: case AX_KEY_RGUI: case AX_KEY_MENU: return 0;
	default: break;
	}

	/* keypad: map to nav keys when NumLock is off, or to chars when on */
	static const struct { uint8_t kp, nav; uint8_t ch; } kpmap[] = {
		{ AX_KEY_KP_7, AX_KEY_HOME, '7' }, { AX_KEY_KP_8, AX_KEY_UP, '8' },
		{ AX_KEY_KP_9, AX_KEY_PGUP, '9' }, { AX_KEY_KP_4, AX_KEY_LEFT, '4' },
		{ AX_KEY_KP_5, AX_KEY_NONE, '5' }, { AX_KEY_KP_6, AX_KEY_RIGHT, '6' },
		{ AX_KEY_KP_1, AX_KEY_END, '1' }, { AX_KEY_KP_2, AX_KEY_DOWN, '2' },
		{ AX_KEY_KP_3, AX_KEY_PGDN, '3' }, { AX_KEY_KP_0, AX_KEY_INSERT, '0' },
		{ AX_KEY_KP_DOT, AX_KEY_DELETE, '.' },
	};
	for (size_t i = 0; i < sizeof kpmap / sizeof kpmap[0]; i++) {
		if (kpmap[i].kp != key)
			continue;
		/* Shift inverts NumLock, as on PC keyboards */
		bool num = (kb->leds & AX_KBD_LED_NUM) != 0;
		if (num != shift)
			return put(out, 0, kpmap[i].ch);
		if (kpmap[i].nav == AX_KEY_NONE)
			return 0;
		key = kpmap[i].nav;
		mp = modparam((uint8_t)(seqmods & ~(AX_KBD_MOD_LSHIFT | AX_KBD_MOD_RSHIFT)));
		break;
	}
	switch (key) {
	case AX_KEY_KP_ENTER: key = AX_KEY_ENTER; break;
	case AX_KEY_KP_SLASH: return put(out, 0, '/');
	case AX_KEY_KP_STAR:  return put(out, 0, '*');
	case AX_KEY_KP_MINUS: return put(out, 0, '-');
	case AX_KEY_KP_PLUS:  return put(out, 0, '+');
	default: break;
	}

	switch (key) {
	case AX_KEY_UP:    return seq(out, mp, 0, 'A', false);
	case AX_KEY_DOWN:  return seq(out, mp, 0, 'B', false);
	case AX_KEY_RIGHT: return seq(out, mp, 0, 'C', false);
	case AX_KEY_LEFT:  return seq(out, mp, 0, 'D', false);
	case AX_KEY_END:   return seq(out, mp, 0, 'F', false);
	case AX_KEY_HOME:  return seq(out, mp, 0, 'H', false);
	case AX_KEY_INSERT: return seq(out, mp, 2, '~', false);
	case AX_KEY_DELETE: return seq(out, mp, 3, '~', false);
	case AX_KEY_PGUP:  return seq(out, mp, 5, '~', false);
	case AX_KEY_PGDN:  return seq(out, mp, 6, '~', false);
	case AX_KEY_F1: return seq(out, mp, 0, 'P', true);
	case AX_KEY_F2: return seq(out, mp, 0, 'Q', true);
	case AX_KEY_F3: return seq(out, mp, 0, 'R', true);
	case AX_KEY_F4: return seq(out, mp, 0, 'S', true);
	case AX_KEY_F5: return seq(out, mp, 15, '~', false);
	case AX_KEY_F6: return seq(out, mp, 17, '~', false);
	case AX_KEY_F7: return seq(out, mp, 18, '~', false);
	case AX_KEY_F8: return seq(out, mp, 19, '~', false);
	case AX_KEY_F9: return seq(out, mp, 20, '~', false);
	case AX_KEY_F10: return seq(out, mp, 21, '~', false);
	case AX_KEY_F11: return seq(out, mp, 23, '~', false);
	case AX_KEY_F12: return seq(out, mp, 24, '~', false);
	default: break;
	}

	size_t n = 0;
	uint8_t c = 0;
	switch (key) {
	case AX_KEY_ENTER: c = '\r'; break;
	case AX_KEY_BACKSPACE: c = 0x7f; break;
	case AX_KEY_ESC: c = 0x1b; break;
	case AX_KEY_TAB:
		if (shift && !ctrl && !alt) {
			n = put(out, n, 0x1b); n = put(out, n, '[');
			return put(out, n, 'Z');
		}
		c = '\t';
		break;
	default: {
		const uint8_t *layer = kb->map->normal;
		bool caps = (kb->leds & AX_KBD_LED_CAPS) != 0;
		if (altgr)
			layer = kb->map->altgr;
		else if (shift)
			layer = kb->map->shifted;
		c = layer[key];
		/* CapsLock only affects letters, and inverts Shift for them */
		if (!altgr && caps && is_letter(kb->map->normal[key]))
			c = (shift ? kb->map->normal : kb->map->shifted)[key];
		break;
	}
	}
	if (c == 0)
		return 0;
	if (ctrl) {
		if (c >= '@' && c <= '_')
			c &= 0x1f;
		else if (c >= 'a' && c <= 'z')
			c &= 0x1f;
		else if (c == ' ')
			c = 0;
		else if (c == '?')
			c = 0x7f;
		/* other ctrl combos pass through unchanged */
	}
	if (alt)
		n = put(out, n, 0x1b);
	return put(out, n, c);
}
