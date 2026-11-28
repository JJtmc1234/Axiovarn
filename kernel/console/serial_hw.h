// SPDX-License-Identifier: GPL-3.0-only
/* Adapter between the serial console and the L06 serial driver
 * (kernel/include/ax/serial.h). L06's driver is TX only: serial_putc() is
 * raw (no LF translation; only serial_puts() translates) and there is no RX,
 * so RX is ours (serial_rx_hw.c). Owner: L03-W02. */
#ifndef AX_CONSOLE_SERIAL_HW_H
#define AX_CONSOLE_SERIAL_HW_H

/* Transmit one raw byte (serial_putc: spins on THRE, bounded). */
void ax_ser_putc(unsigned char c);
/* Non-blocking receive from COM1: byte 0..255, or -1 if nothing pending. */
int ax_ser_getc_nb(void);
/* Enable/disable the UART "received data available" interrupt (IER bit 0). */
void ax_ser_rx_irq_enable(int on);

#endif
