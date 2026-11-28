// SPDX-License-Identifier: MIT
// AXT-SRC: ../kbd_decode.c ../kbd_translate.c ../kbd_keymap_us.c ../kbd_i8042.c ../kbd_conin.c
/* Host tests for keyboard -> console input wiring. Host tested only.
 * Needs W09's kernel/include/ax/inring.h (declarations only); ax_conin_put is
 * replaced by a recording fake and the i8042 is simulated. */
#include "axtest.h"
#include <ax/kbd.h>
#include <ax/inring.h>

static uint8_t rec[128]; static size_t nrec; static int src_bad, full_after = -1;
int ax_conin_put(enum ax_conin_src src, uint8_t c)
{
	if (src != AX_CONIN_KBD) src_bad++;
	if (full_after >= 0 && (int)nrec >= full_after) return 0;
	if (nrec < sizeof rec) rec[nrec++] = c;
	return 1;
}

static struct { uint8_t q[64]; uint8_t aux[64]; int n, rd; uint8_t cfg;
	int led_state; uint8_t leds; int led_cmds; } sim;
static void sim_reset(uint8_t cfg) { for (unsigned i = 0; i < sizeof sim; i++) ((char *)&sim)[i] = 0; sim.cfg = cfg; nrec = 0; src_bad = 0; full_after = -1; }
static void push(uint8_t b, int aux) { sim.q[sim.n] = b; sim.aux[sim.n++] = (uint8_t)aux; }
static uint8_t sim_inb(uint16_t p)
{
	if (p == 0x64) return (sim.rd < sim.n) ? (uint8_t)(0x01 | (sim.aux[sim.rd] ? 0x20 : 0)) : 0;
	return sim.rd < sim.n ? sim.q[sim.rd++] : 0;
}
static void sim_outb(uint16_t p, uint8_t v)
{
	if (p == 0x64 && v == 0x20) push(sim.cfg, 0);
	else if (p == 0x60) {
		if (sim.led_state == 0 && v == 0xED) { sim.led_state = 1; sim.led_cmds++; push(0xFA, 0); }
		else if (sim.led_state == 1) { sim.leds = v; sim.led_state = 0; push(0xFA, 0); }
	}
}
static const struct ax_i8042_io io = { sim_inb, sim_outb };

AXT_TEST(poll_feeds_kbd_ring) {
	struct ax_i8042 c; sim_reset(0x40);
	AXT_ASSERT(ax_i8042_init(&c, &io, &ax_keymap_us));
	push(0x1E, 0); push(0x9E, 0); push(0x1C, 0); push(0x9C, 0);	/* a, Enter */
	push(0xE0, 0); push(0x48, 0); push(0xE0, 0); push(0xC8, 0);	/* Up */
	AXT_ASSERT_EQ(ax_kbd_poll(&c), 5);
	AXT_ASSERT_MEM_EQ(rec, "a\r\x1b[A", 5);
	AXT_ASSERT_EQ(src_bad, 0);
	AXT_ASSERT_EQ(ax_kbd_poll(&c), 0);	/* nothing pending */
}
AXT_TEST(full_ring_does_not_stall) {
	struct ax_i8042 c; sim_reset(0x40);
	AXT_ASSERT(ax_i8042_init(&c, &io, &ax_keymap_us));
	full_after = 1;
	push(0x1E, 0); push(0x30, 0); push(0x2E, 0);
	AXT_ASSERT_EQ(ax_kbd_poll(&c), 3);	/* drained and dropped, controller empty */
	AXT_ASSERT_EQ(nrec, 1);
	AXT_ASSERT_EQ(sim.rd, sim.n);
}
AXT_TEST(pump_leaves_leds_alone) {
	struct ax_i8042 c; sim_reset(0x40);
	AXT_ASSERT(ax_i8042_init(&c, &io, &ax_keymap_us));
	push(0x3A, 0); push(0xBA, 0);		/* CapsLock */
	AXT_ASSERT_EQ(ax_i8042_pump(&c), 0);
	AXT_ASSERT_EQ(sim.led_cmds, 0);		/* ISR-safe: no device handshake */
	AXT_ASSERT(c.kb.leds_dirty);
	ax_i8042_leds_flush(&c);
	AXT_ASSERT_EQ(sim.led_cmds, 1);
	AXT_ASSERT_EQ(sim.leds, AX_KBD_LED_CAPS);
}
AXT_TEST(poll_sends_leds_from_thread_path) {
	struct ax_i8042 c; sim_reset(0x40);
	AXT_ASSERT(ax_i8042_init(&c, &io, &ax_keymap_us));
	push(0x45, 0); push(0xC5, 0);		/* NumLock */
	AXT_ASSERT_EQ(ax_kbd_poll(&c), 0);
	AXT_ASSERT_EQ(sim.leds, AX_KBD_LED_NUM);
}
AXT_TEST(irq_owned_locks_out_polling) {
	struct ax_i8042 c; sim_reset(0x40);
	AXT_ASSERT(ax_i8042_init(&c, &io, &ax_keymap_us));
	c.irq_owned = true;			/* what ax_i8042_irq_enable sets */
	push(0x1E, 0);
	int rd0 = sim.rd;			/* init already consumed the config byte */
	AXT_ASSERT_EQ(ax_kbd_poll(&c), 0);
	AXT_ASSERT_EQ(nrec, 0);
	AXT_ASSERT_EQ(sim.rd, rd0);		/* byte still in the controller */
	uint8_t b[8];
	AXT_ASSERT_EQ(ax_i8042_poll(&c, b, sizeof b), 0);
	AXT_ASSERT_EQ(ax_i8042_pump(&c), 1);	/* the ISR path still works */
	AXT_ASSERT_EQ(rec[0], 'a');
}
AXT_SUITE(kbd_conin, poll_feeds_kbd_ring, full_ring_does_not_stall, pump_leaves_leds_alone,
	poll_sends_leds_from_thread_path, irq_owned_locks_out_polling)
