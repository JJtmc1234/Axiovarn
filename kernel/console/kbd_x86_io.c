/* SPDX-License-Identifier: GPL-3.0-only */
/* x86 port I/O for the i8042 driver. Not usable on the host. */
#include <ax/kbd.h>

static uint8_t x86_inb(uint16_t port)
{
	uint8_t v;
	__asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
	return v;
}

static void x86_outb(uint16_t port, uint8_t v)
{
	__asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}

const struct ax_i8042_io ax_i8042_x86_io = { x86_inb, x86_outb };
