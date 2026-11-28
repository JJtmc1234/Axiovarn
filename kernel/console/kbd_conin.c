/* SPDX-License-Identifier: GPL-3.0-only */
/* Keyboard -> console input ring (AX_CONIN_KBD). One producer per source. */
#include <ax/kbd.h>
#include <ax/inring.h>

size_t ax_i8042_pump(struct ax_i8042 *c)
{
	uint8_t buf[2 * AX_KBD_MAX_SEQ];
	size_t n, total = 0;

	do {
		n = ax_i8042_drain(c, buf, sizeof buf);
		for (size_t i = 0; i < n; i++)
			(void)ax_conin_put(AX_CONIN_KBD, buf[i]); /* full: dropped, counted */
		total += n;
	} while (n != 0);
	return total;
}

size_t ax_kbd_poll(struct ax_i8042 *c)
{
	if (c->irq_owned)
		return 0;
	size_t n = ax_i8042_pump(c);
	ax_i8042_leds_flush(c);
	return n;
}
