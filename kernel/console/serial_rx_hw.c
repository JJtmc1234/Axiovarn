// SPDX-License-Identifier: GPL-3.0-only
/* COM1 hardware glue for the serial console: TX via L06's serial_putc, RX and
 * RX-interrupt enable ours (L06 has no RX). Port I/O is stubbed on the host
 * (define AXV_CONSOLE_HOST_TEST and provide inb/outb). NEVER define
 * AXV_CONSOLE_HOST_TEST in the kernel build: it removes the real inb/outb.
 * Line errors (break etc.) are discarded, so a break arrives as a 0x00 byte. L06 init leaves IER=0
 * and the FIFO on, so RX is pure polling until ax_ser_rx_irq_enable(1). */
#include <ax/serial.h>
#include "serial_hw.h"

#define COM1     0x3F8
#define REG_DATA 0
#define REG_IER  1
#define REG_LSR  5
#define LSR_DR   0x01 /* data ready */
#define LSR_ERR  0x9E /* overrun, parity, framing, break, FIFO error */
#define IER_RDA  0x01

#ifdef AXV_CONSOLE_HOST_TEST
void outb(unsigned short port, unsigned char v);
unsigned char inb(unsigned short port);
#else
static inline void outb(unsigned short port, unsigned char v)
{
	__asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}
static inline unsigned char inb(unsigned short port)
{
	unsigned char v;
	__asm__ volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
	return v;
}
#endif

void ax_ser_putc(unsigned char c)
{
	serial_putc((char)c);
}

int ax_ser_getc_nb(void)
{
	unsigned char lsr = inb(COM1 + REG_LSR);

	if (!(lsr & LSR_DR))
		return -1;
	/* Line errors do not stop the byte: it is still read (and the error
	 * bits clear on the LSR read), so the FIFO keeps draining. */
	(void)(lsr & LSR_ERR);
	return inb(COM1 + REG_DATA);
}

void ax_ser_rx_irq_enable(int on)
{
	unsigned char ier = inb(COM1 + REG_IER);

	outb(COM1 + REG_IER, on ? (ier | IER_RDA) : (ier & (unsigned char)~IER_RDA));
}
