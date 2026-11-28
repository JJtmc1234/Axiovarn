/* SPDX-License-Identifier: GPL-3.0-only */
/* i8042 polling driver for the keyboard (port 1). */
#include <ax/kbd.h>

#define PORT_DATA 0x60
#define PORT_CMD  0x64
#define ST_OBF    0x01	/* output buffer full */
#define ST_IBF    0x02	/* input buffer full */
#define ST_AUXB   0x20	/* byte came from the aux (mouse) port */
#define CFG_TRANS 0x40	/* controller translates set 2 -> set 1 */
#define SPIN 100000u

static bool wait_in_clear(struct ax_i8042 *c)
{
	for (unsigned i = 0; i < SPIN; i++)
		if (!(c->io->inb(PORT_CMD) & ST_IBF))
			return true;
	return false;
}

static bool wait_out_full(struct ax_i8042 *c)
{
	for (unsigned i = 0; i < SPIN; i++)
		if (c->io->inb(PORT_CMD) & ST_OBF)
			return true;
	return false;
}

static bool ctl_cmd(struct ax_i8042 *c, uint8_t cmd)
{
	if (!wait_in_clear(c))
		return false;
	c->io->outb(PORT_CMD, cmd);
	return true;
}

bool ax_i8042_init(struct ax_i8042 *c, const struct ax_i8042_io *io,
		   const struct ax_keymap *map)
{
	c->io = io;
	c->irq_owned = false;
	ax_kbd_init(&c->kb, map);
	/* flush stale output (bounded) */
	for (unsigned i = 0; i < 64 && (io->inb(PORT_CMD) & ST_OBF); i++)
		(void)io->inb(PORT_DATA);
	if (!ctl_cmd(c, 0x20) || !wait_out_full(c))	/* read config byte */
		return false;
	uint8_t cfg = io->inb(PORT_DATA);
	ax_kbd_decoder_init(&c->dec, (cfg & CFG_TRANS) ? AX_SCANSET_1 : AX_SCANSET_2);
	return ctl_cmd(c, 0xAE);			/* enable first port */
}

static void send_leds(struct ax_i8042 *c)
{
	/* 0xED <leds>, each acked with 0xFA; bounded, best effort. ACK bytes
	 * are consumed here so the decoder never sees them. */
	uint8_t seqb[2] = { 0xED, c->kb.leds & 7 };
	for (int i = 0; i < 2; i++) {
		if (!wait_in_clear(c))
			return;
		c->io->outb(PORT_DATA, seqb[i]);
		if (!wait_out_full(c))
			return;
		if (c->io->inb(PORT_DATA) != 0xFA)
			return;
	}
}

size_t ax_i8042_drain(struct ax_i8042 *c, uint8_t *out, size_t cap)
{
	size_t n = 0;
	while (cap - n >= AX_KBD_MAX_SEQ) {
		uint8_t st = c->io->inb(PORT_CMD);
		if (!(st & ST_OBF))
			break;
		uint8_t b = c->io->inb(PORT_DATA);
		if (st & ST_AUXB)
			continue;
		struct ax_key_event ev;
		if (ax_kbd_decoder_feed(&c->dec, b, &ev))
			n += ax_kbd_translate(&c->kb, &ev, out + n, cap - n);
	}
	return n;
}

void ax_i8042_leds_flush(struct ax_i8042 *c)
{
	if (c->kb.leds_dirty) {
		c->kb.leds_dirty = false;
		send_leds(c);
	}
}

size_t ax_i8042_poll(struct ax_i8042 *c, uint8_t *out, size_t cap)
{
	if (c->irq_owned)
		return 0;
	size_t n = ax_i8042_drain(c, out, cap);
	ax_i8042_leds_flush(c);
	return n;
}
