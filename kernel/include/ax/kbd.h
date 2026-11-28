/* SPDX-License-Identifier: GPL-3.0-only */
/* PS/2 keyboard: scancode decode -> keycodes -> characters (T007, L03-W08).
 * Pure logic (decode/translate) has no port I/O and is host testable.
 * Freestanding: only stdint/stddef/stdbool. */
#ifndef AX_KBD_H
#define AX_KBD_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Set-independent keycodes (position based, not scancodes). */
enum ax_key {
	AX_KEY_NONE = 0,
	AX_KEY_ESC, AX_KEY_1, AX_KEY_2, AX_KEY_3, AX_KEY_4, AX_KEY_5, AX_KEY_6,
	AX_KEY_7, AX_KEY_8, AX_KEY_9, AX_KEY_0, AX_KEY_MINUS, AX_KEY_EQUAL,
	AX_KEY_BACKSPACE, AX_KEY_TAB,
	AX_KEY_Q, AX_KEY_W, AX_KEY_E, AX_KEY_R, AX_KEY_T, AX_KEY_Y, AX_KEY_U,
	AX_KEY_I, AX_KEY_O, AX_KEY_P, AX_KEY_LBRACKET, AX_KEY_RBRACKET,
	AX_KEY_ENTER, AX_KEY_LCTRL,
	AX_KEY_A, AX_KEY_S, AX_KEY_D, AX_KEY_F, AX_KEY_G, AX_KEY_H, AX_KEY_J,
	AX_KEY_K, AX_KEY_L, AX_KEY_SEMICOLON, AX_KEY_APOSTROPHE, AX_KEY_GRAVE,
	AX_KEY_LSHIFT, AX_KEY_BACKSLASH,
	AX_KEY_Z, AX_KEY_X, AX_KEY_C, AX_KEY_V, AX_KEY_B, AX_KEY_N, AX_KEY_M,
	AX_KEY_COMMA, AX_KEY_DOT, AX_KEY_SLASH, AX_KEY_RSHIFT, AX_KEY_KP_STAR,
	AX_KEY_LALT, AX_KEY_SPACE, AX_KEY_CAPSLOCK,
	AX_KEY_F1, AX_KEY_F2, AX_KEY_F3, AX_KEY_F4, AX_KEY_F5, AX_KEY_F6,
	AX_KEY_F7, AX_KEY_F8, AX_KEY_F9, AX_KEY_F10, AX_KEY_F11, AX_KEY_F12,
	AX_KEY_NUMLOCK, AX_KEY_SCROLLLOCK,
	AX_KEY_KP_7, AX_KEY_KP_8, AX_KEY_KP_9, AX_KEY_KP_MINUS,
	AX_KEY_KP_4, AX_KEY_KP_5, AX_KEY_KP_6, AX_KEY_KP_PLUS,
	AX_KEY_KP_1, AX_KEY_KP_2, AX_KEY_KP_3, AX_KEY_KP_0, AX_KEY_KP_DOT,
	AX_KEY_ISO,		/* extra key left of Z on 102/105-key boards */
	/* extended (E0-prefixed) keys */
	AX_KEY_RCTRL, AX_KEY_RALT, AX_KEY_KP_ENTER, AX_KEY_KP_SLASH,
	AX_KEY_HOME, AX_KEY_UP, AX_KEY_PGUP, AX_KEY_LEFT, AX_KEY_RIGHT,
	AX_KEY_END, AX_KEY_DOWN, AX_KEY_PGDN, AX_KEY_INSERT, AX_KEY_DELETE,
	AX_KEY_LGUI, AX_KEY_RGUI, AX_KEY_MENU,
	AX_KEY_COUNT
};

struct ax_key_event {
	uint8_t key;		/* enum ax_key */
	bool pressed;		/* false = released */
};

/* ---- scancode decoder (no I/O) ---- */
enum ax_scanset { AX_SCANSET_1 = 1, AX_SCANSET_2 = 2 };

struct ax_kbd_decoder {
	uint8_t set;
	uint8_t state;		/* internal */
	uint8_t skip;		/* bytes left to swallow (Pause sequence) */
};

void ax_kbd_decoder_init(struct ax_kbd_decoder *d, enum ax_scanset set);
/* Feed one byte. Returns true and fills *ev when a key event completed.
 * Unknown/ignored sequences (fake shifts, Pause, 0xAA/0xFA/0xFE replies)
 * return false. */
bool ax_kbd_decoder_feed(struct ax_kbd_decoder *d, uint8_t byte,
			 struct ax_key_event *ev);

/* ---- keymap (table driven; add layouts by defining another table) ---- */
struct ax_keymap {
	const char *name;
	const uint8_t *normal;	/* [AX_KEY_COUNT], 0 = no character */
	const uint8_t *shifted;	/* [AX_KEY_COUNT] */
	const uint8_t *altgr;	/* [AX_KEY_COUNT] or NULL: then RAlt acts as Alt */
};
extern const struct ax_keymap ax_keymap_us;

/* ---- translator: key events -> bytes for the console ---- */
#define AX_KBD_MOD_LSHIFT 0x01
#define AX_KBD_MOD_RSHIFT 0x02
#define AX_KBD_MOD_LCTRL  0x04
#define AX_KBD_MOD_RCTRL  0x08
#define AX_KBD_MOD_LALT   0x10
#define AX_KBD_MOD_RALT   0x20

#define AX_KBD_LED_SCROLL 0x01	/* matches i8042 0xED argument bits */
#define AX_KBD_LED_NUM    0x02
#define AX_KBD_LED_CAPS   0x04

#define AX_KBD_MAX_SEQ 8	/* longest output of one key event */

struct ax_kbd {
	const struct ax_keymap *map;
	uint8_t mods;		/* AX_KBD_MOD_* currently held */
	uint8_t leds;		/* AX_KBD_LED_* lock state */
	bool leds_dirty;	/* set when locks changed; hardware layer clears */
};

void ax_kbd_init(struct ax_kbd *kb, const struct ax_keymap *map);
/* Process one event; writes up to AX_KBD_MAX_SEQ bytes to out (cap must be
 * >= AX_KBD_MAX_SEQ). Returns the byte count (0 for modifiers/releases).
 * Enter -> '\r', Backspace -> 0x7f, Tab -> '\t', Shift-Tab -> ESC [ Z,
 * Alt+x -> ESC x, Ctrl+letter -> 0x01..0x1a. Arrows/Home/End/Ins/Del/PgUp/
 * PgDn/F1-F12 -> xterm sequences (ESC [ 1 ; <m> A style with modifiers).
 * Keypad follows NumLock (off -> navigation sequences). */
size_t ax_kbd_translate(struct ax_kbd *kb, const struct ax_key_event *ev,
			uint8_t *out, size_t cap);

/* ---- i8042 polling driver ---- */
struct ax_i8042_io {
	uint8_t (*inb)(uint16_t port);
	void (*outb)(uint16_t port, uint8_t val);
};
extern const struct ax_i8042_io ax_i8042_x86_io;	/* kbd_x86_io.c */

struct ax_i8042 {
	const struct ax_i8042_io *io;
	struct ax_kbd_decoder dec;
	struct ax_kbd kb;
	bool irq_owned;		/* set by ax_i8042_irq_enable: ISR is the only producer */
};

/* Flush, read controller config (translation bit picks scancode set 1 vs 2),
 * enable the first port. Does not reprogram the controller. Returns false if
 * the controller never became ready. */
bool ax_i8042_init(struct ax_i8042 *c, const struct ax_i8042_io *io,
		   const struct ax_keymap *map);
/* Drain pending keyboard bytes (mouse bytes are discarded), decode and
 * translate. Writes at most cap bytes (cap >= AX_KBD_MAX_SEQ); stops early
 * when fewer than AX_KBD_MAX_SEQ bytes of room remain, leaving the rest in
 * the controller for the next call. Returns bytes written. Never touches the
 * LEDs, so it is safe to call from an ISR (no busy-wait on the device). */
size_t ax_i8042_drain(struct ax_i8042 *c, uint8_t *out, size_t cap);
/* Send pending lock-key LED state (0xED, bounded busy-wait). Thread context
 * only, and only while polling: it consumes the device's ACK bytes, which an
 * IRQ handler would race for. No-op when nothing changed. */
void ax_i8042_leds_flush(struct ax_i8042 *c);
/* ax_i8042_drain() followed by ax_i8042_leds_flush(). Returns 0 and does
 * nothing if the IRQ path owns the controller. */
size_t ax_i8042_poll(struct ax_i8042 *c, uint8_t *out, size_t cap);

/* ---- console wiring (kbd_conin.c; needs ax/inring.h) ----
 * Single producer for AX_CONIN_KBD: use either ax_kbd_poll() from a poll
 * loop, or the IRQ path below, never both. */
/* Drain the controller into ax_conin_put(AX_CONIN_KBD, byte); no LEDs.
 * Returns bytes delivered (a full ring drops and counts, see inring.h). */
size_t ax_i8042_pump(struct ax_i8042 *c);
/* Polling-mode entry: refuses (returns 0) if the IRQ path owns the source;
 * else ax_i8042_pump() then ax_i8042_leds_flush(). Call from the main loop. */
size_t ax_kbd_poll(struct ax_i8042 *c);

/* ---- IRQ1 path (kbd_irq.c; needs ax/irq.h and ax/inring.h) ----
 * Optional, compile-checked only. Polling stays the default. Once enabled
 * the ISR owns the controller and the LEDs are no longer updated (the LED
 * handshake cannot be done safely from either side); ax_kbd_poll() and
 * ax_i8042_poll() return 0. Sets irq_owned only if the request succeeds. */
int ax_i8042_irq_enable(struct ax_i8042 *c);	/* 0 or -1 (as ax_irq_request_isa) */
void ax_i8042_irq_disable(struct ax_i8042 *c);

#endif
