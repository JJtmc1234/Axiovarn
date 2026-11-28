/* SPDX-License-Identifier: GPL-3.0-only */
/* IRQ1 hookup for the i8042 keyboard. Compile-checked against L04's irq.h
 * only; never run in a booted kernel. The dispatcher sends EOI, we must not.
 * No LED traffic here: the ISR never busy-waits on the device. */
#include <ax/kbd.h>
#include <ax/irq.h>
#include <ax/inring.h>

#define KBD_ISA_IRQ 1

static void kbd_isr(void *ctx)
{
	struct ax_i8042 *c = ctx;

	(void)ax_i8042_pump(c);
	c->kb.leds_dirty = false;	/* LEDs unsupported in IRQ mode */
}

int ax_i8042_irq_enable(struct ax_i8042 *c)
{
	/* Set before the request: the ISR may fire as soon as it is unmasked
	 * and polling must already be locked out. */
	c->irq_owned = true;
	int rc = ax_irq_request_isa(KBD_ISA_IRQ, kbd_isr, c);
	if (rc != 0)
		c->irq_owned = false;
	return rc;
}

void ax_i8042_irq_disable(struct ax_i8042 *c)
{
	ax_irq_free_isa(KBD_ISA_IRQ);
	c->irq_owned = false;
}
