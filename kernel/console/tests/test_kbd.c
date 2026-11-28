// SPDX-License-Identifier: MIT
// AXT-SRC: ../kbd_decode.c ../kbd_translate.c ../kbd_keymap_us.c ../kbd_i8042.c
/* Host tests for the PS/2 keyboard unit. Host tested only: nothing here runs
 * in a booted kernel; the i8042 is a simulated controller. */
#include "axtest.h"
#include <ax/kbd.h>

static struct ax_kbd_decoder dec;
static struct ax_kbd kb;
static char got[64];

/* feed bytes, translate, return output as string */
static const char *run(const uint8_t *b, size_t n)
{
	size_t o = 0;
	for (size_t i = 0; i < n; i++) {
		struct ax_key_event ev;
		if (ax_kbd_decoder_feed(&dec, b[i], &ev)) {
			uint8_t out[AX_KBD_MAX_SEQ];
			size_t k = ax_kbd_translate(&kb, &ev, out, sizeof out);
			for (size_t j = 0; j < k && o < sizeof got - 1; j++)
				got[o++] = (char)out[j];
		}
	}
	got[o] = 0;
	return got;
}
#define RUN(set, ...) (setup(set), run((const uint8_t[]){__VA_ARGS__}, \
	sizeof((const uint8_t[]){__VA_ARGS__})))
static void setup(int set)
{
	ax_kbd_decoder_init(&dec, set);
	ax_kbd_init(&kb, &ax_keymap_us);
}
#define CONT(...) run((const uint8_t[]){__VA_ARGS__}, sizeof((const uint8_t[]){__VA_ARGS__}))

AXT_TEST(set1_letters) { AXT_ASSERT_STR_EQ(RUN(1, 0x1E, 0x9E, 0x30, 0xB0), "ab"); }
AXT_TEST(set2_letters) { AXT_ASSERT_STR_EQ(RUN(2, 0x1C, 0xF0, 0x1C, 0x32, 0xF0, 0x32), "ab"); }
AXT_TEST(set1_shift) {
	/* LShift down, A, LShift up, A */
	AXT_ASSERT_STR_EQ(RUN(1, 0x2A, 0x1E, 0x9E, 0xAA, 0x1E), "Aa");
}
AXT_TEST(set2_shift_digits) {
	AXT_ASSERT_STR_EQ(RUN(2, 0x12, 0x16, 0xF0, 0x16, 0xF0, 0x12, 0x16), "!1");
}
AXT_TEST(set1_ctrl) {
	AXT_ASSERT_STR_EQ(RUN(1, 0x1D, 0x2E, 0xAE, 0x9D), "\x03");	/* Ctrl-C */
	AXT_ASSERT_STR_EQ(CONT(0x1D, 0x20, 0xA0, 0x9D), "\x04");	/* Ctrl-D */
	AXT_ASSERT_STR_EQ(CONT(0x1D, 0x16, 0x96, 0x9D), "\x15");	/* Ctrl-U */
}
AXT_TEST(alt_prefix) { AXT_ASSERT_STR_EQ(RUN(1, 0x38, 0x2D, 0xAD, 0xB8), "\x1b" "x"); }
AXT_TEST(caps_lock) {
	/* Caps on: letters upper, digits unchanged; Shift inverts letters */
	AXT_ASSERT_STR_EQ(RUN(1, 0x3A, 0xBA, 0x1E, 0x9E, 0x02, 0x82), "A1");
	AXT_ASSERT(kb.leds & AX_KBD_LED_CAPS);
	AXT_ASSERT(kb.leds_dirty);
	AXT_ASSERT_STR_EQ(CONT(0x2A, 0x1E, 0x9E, 0xAA), "a");
	AXT_ASSERT_STR_EQ(CONT(0x3A, 0xBA, 0x1E, 0x9E), "a");	/* off again */
}
AXT_TEST(set1_arrows_extended) {
	AXT_ASSERT_STR_EQ(RUN(1, 0xE0, 0x48, 0xE0, 0xC8, 0xE0, 0x50, 0xE0, 0x4B, 0xE0, 0x4D),
			  "\x1b[A\x1b[B\x1b[D\x1b[C");
}
AXT_TEST(set1_nav_keys) {
	AXT_ASSERT_STR_EQ(RUN(1, 0xE0, 0x47, 0xE0, 0x4F, 0xE0, 0x53, 0xE0, 0x52, 0xE0, 0x49, 0xE0, 0x51),
			  "\x1b[H\x1b[F\x1b[3~\x1b[2~\x1b[5~\x1b[6~");
}
AXT_TEST(set2_extended) {
	/* Up make, Up break, Delete make, Home make+break */
	AXT_ASSERT_STR_EQ(RUN(2, 0xE0, 0x75, 0xE0, 0xF0, 0x75, 0xE0, 0x71, 0xE0, 0x6C, 0xE0, 0xF0, 0x6C),
			  "\x1b[A\x1b[3~\x1b[H");
}
AXT_TEST(modified_arrow) {
	AXT_ASSERT_STR_EQ(RUN(1, 0x1D, 0xE0, 0x4D, 0x9D), "\x1b[1;5C");	/* Ctrl-Right */
	AXT_ASSERT_STR_EQ(CONT(0x2A, 0xE0, 0x48, 0xAA), "\x1b[1;2A");	/* Shift-Up */
	AXT_ASSERT_STR_EQ(CONT(0x38, 0xE0, 0x53, 0xB8), "\x1b[3;3~");	/* Alt-Del */
}
AXT_TEST(function_keys) {
	AXT_ASSERT_STR_EQ(RUN(1, 0x3B, 0x3F, 0x57), "\x1bOP\x1b[15~\x1b[23~");
	AXT_ASSERT_STR_EQ(RUN(2, 0x05, 0x03, 0x78), "\x1bOP\x1b[15~\x1b[23~");
}
AXT_TEST(fake_shift_and_pause_ignored) {
	/* PrintScreen/Insert fake-shift E0 2A ... must not change shift state */
	AXT_ASSERT_STR_EQ(RUN(1, 0xE0, 0x2A, 0xE0, 0x47, 0xE0, 0xC7, 0xE0, 0xAA, 0x1E), "\x1b[Ha");
	/* Pause set 1 */
	AXT_ASSERT_STR_EQ(RUN(1, 0xE1, 0x1D, 0x45, 0xE1, 0x9D, 0xC5, 0x1E), "a");
	/* Pause set 2 */
	AXT_ASSERT_STR_EQ(RUN(2, 0xE1, 0x14, 0x77, 0xE1, 0xF0, 0x14, 0xF0, 0x77, 0x1C), "a");
}
AXT_TEST(special_chars) {
	AXT_ASSERT_STR_EQ(RUN(1, 0x1C, 0x0E, 0x0F, 0x01, 0x39), "\r\x7f\t\x1b ");
	AXT_ASSERT_STR_EQ(CONT(0x2A, 0x0F, 0xAA), "\x1b[Z");
}
AXT_TEST(numlock_keypad) {
	AXT_ASSERT_STR_EQ(RUN(1, 0x4B, 0x47), "\x1b[D\x1b[H");	/* off: nav */
	AXT_ASSERT_STR_EQ(CONT(0x45, 0xC5, 0x4B, 0x47), "47");	/* on: digits */
	AXT_ASSERT_STR_EQ(CONT(0xE0, 0x1C), "\r");		/* KP Enter */
}
AXT_TEST(full_us_printable) {
	/* every key with a normal char decodes in both sets to that char */
	static const uint8_t s1[] = { 0x02,0x03,0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,0x0C,0x0D,
		0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1A,0x1B,
		0x1E,0x1F,0x20,0x21,0x22,0x23,0x24,0x25,0x26,0x27,0x28,0x29,0x2B,
		0x2C,0x2D,0x2E,0x2F,0x30,0x31,0x32,0x33,0x34,0x35,0x39 };
	const char *exp = "1234567890-=qwertyuiop[]asdfghjkl;'`\\zxcvbnm,./ ";
	AXT_ASSERT_EQ(sizeof s1, strlen(exp));
	setup(1);
	AXT_ASSERT_STR_EQ(run(s1, sizeof s1), exp);
	static const uint8_t s2[] = { 0x16,0x1E,0x26,0x25,0x2E,0x36,0x3D,0x3E,0x46,0x45,0x4E,0x55,
		0x15,0x1D,0x24,0x2D,0x2C,0x35,0x3C,0x43,0x44,0x4D,0x54,0x5B,
		0x1C,0x1B,0x23,0x2B,0x34,0x33,0x3B,0x42,0x4B,0x4C,0x52,0x0E,0x5D,
		0x1A,0x22,0x21,0x2A,0x32,0x31,0x3A,0x41,0x49,0x4A,0x29 };
	AXT_ASSERT_EQ(sizeof s2, strlen(exp));
	setup(2);
	AXT_ASSERT_STR_EQ(run(s2, sizeof s2), exp);
}
AXT_TEST(device_replies_ignored) {
	AXT_ASSERT_STR_EQ(RUN(2, 0xFA, 0xAA, 0xFA, 0x1C), "a");
}

/* ---- simulated i8042 ---- */
static struct { uint8_t q[64]; uint8_t aux[64]; int n, rd; uint8_t cfg;
	int cmd_seen[8]; int led_state; uint8_t leds; } sim;
static void sim_reset(uint8_t cfg) { for (unsigned i = 0; i < sizeof sim; i++) ((char *)&sim)[i] = 0; sim.cfg = cfg; }
static void sim_push(uint8_t b, int aux) { sim.q[sim.n] = b; sim.aux[sim.n++] = (uint8_t)aux; }
static uint8_t sim_inb(uint16_t p)
{
	if (p == 0x64) return (sim.rd < sim.n) ? (uint8_t)(0x01 | (sim.aux[sim.rd] ? 0x20 : 0)) : 0;
	return sim.rd < sim.n ? sim.q[sim.rd++] : 0;
}
static void sim_outb(uint16_t p, uint8_t v)
{
	if (p == 0x64 && v == 0x20) { sim_push(sim.cfg, 0); sim.cmd_seen[0]++; }
	else if (p == 0x64 && v == 0xAE) sim.cmd_seen[1]++;
	else if (p == 0x60) {
		if (sim.led_state == 0 && v == 0xED) { sim.led_state = 1; sim_push(0xFA, 0); }
		else if (sim.led_state == 1) { sim.leds = v; sim.led_state = 0; sim_push(0xFA, 0); }
	}
}
static const struct ax_i8042_io sim_io = { sim_inb, sim_outb };

AXT_TEST(i8042_init_and_poll_set1) {
	struct ax_i8042 c; uint8_t out[32];
	sim_reset(0x40 | 0x01);
	sim_push(0x55, 0);	/* stale byte, must be flushed */
	AXT_ASSERT(ax_i8042_init(&c, &sim_io, &ax_keymap_us));
	AXT_ASSERT_EQ(c.dec.set, 1);
	AXT_ASSERT_EQ(sim.cmd_seen[1], 1);
	sim_push(0x1E, 0); sim_push(0x9E, 0); sim_push(0x99, 1); /* aux byte dropped */ sim_push(0x30, 0);
	size_t n = ax_i8042_poll(&c, out, sizeof out);
	AXT_ASSERT_EQ(n, 2);
	AXT_ASSERT_EQ(out[0], 'a'); AXT_ASSERT_EQ(out[1], 'b');
}
AXT_TEST(i8042_set2_when_no_translation) {
	struct ax_i8042 c; uint8_t out[32];
	sim_reset(0x01);
	AXT_ASSERT(ax_i8042_init(&c, &sim_io, &ax_keymap_us));
	AXT_ASSERT_EQ(c.dec.set, 2);
	sim_push(0x1C, 0); sim_push(0xF0, 0); sim_push(0x1C, 0);
	AXT_ASSERT_EQ(ax_i8042_poll(&c, out, sizeof out), 1);
	AXT_ASSERT_EQ(out[0], 'a');
}
AXT_TEST(i8042_leds_and_cap_limit) {
	struct ax_i8042 c; uint8_t out[AX_KBD_MAX_SEQ];
	sim_reset(0x40);
	AXT_ASSERT(ax_i8042_init(&c, &sim_io, &ax_keymap_us));
	sim_push(0x3A, 0); sim_push(0xBA, 0);	/* CapsLock */
	AXT_ASSERT_EQ(ax_i8042_poll(&c, out, sizeof out), 0);
	AXT_ASSERT_EQ(sim.leds, AX_KBD_LED_CAPS);
	AXT_ASSERT(!c.kb.leds_dirty);
	/* cap == MAX_SEQ: leftover stays queued for the next call */
	sim_push(0x1E, 0); sim_push(0x30, 0);
	AXT_ASSERT_EQ(ax_i8042_poll(&c, out, 8), 1);
	AXT_ASSERT_EQ(ax_i8042_poll(&c, out, 8), 1);
	AXT_ASSERT_EQ(out[0], 'B');
}

AXT_SUITE(kbd, set1_letters, set2_letters, set1_shift, set2_shift_digits, set1_ctrl,
	alt_prefix, caps_lock, set1_arrows_extended, set1_nav_keys, set2_extended,
	modified_arrow, function_keys, fake_shift_and_pause_ignored, special_chars,
	numlock_keypad, full_us_printable, device_replies_ignored,
	i8042_init_and_poll_set1, i8042_set2_when_no_translation, i8042_leds_and_cap_limit)
