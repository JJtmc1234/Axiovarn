/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef AX_SERIAL_H
#define AX_SERIAL_H

/* 16550 UART on COM1 (0x3F8). Polling only, no interrupts. */

/* Init COM1: 115200 8N1, FIFO on. Call once, early. Safe to call again. */
void serial_init(void);

/* Write one byte. Blocks (spins) until the transmitter has room. */
void serial_putc(char c);

/* Write a NUL-terminated string. '\n' is sent as "\r\n". NULL is ignored. */
void serial_puts(const char *s);

#endif
