/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * PL011 polling transmit (T041). Provides the ax/serial.h contract that the
 * shared kernel/core/printk.c calls. The base address is set once from the DTB
 * by arch_a64_main; there is no hardcoded address. No baud/line setup: QEMU
 * needs none (W07, observed); real hardware will.
 */
#include <stdint.h>
#include <ax/serial.h>
#include "a64.h"

#define UARTDR   0x000
#define UARTFR   0x018
#define FR_TXFF  (1u << 5)
#define TX_SPIN_LIMIT 1000000u

static volatile uint8_t *uart_base;

void a64_uart_set_base(uint64_t base)
{
	uart_base = (volatile uint8_t *)(uintptr_t)base;
}

void serial_init(void)
{
}

void serial_putc(char c)
{
	if (!uart_base)
		return;
	for (unsigned spin = 0; spin < TX_SPIN_LIMIT; spin++) {
		if (!(*(volatile uint32_t *)(uart_base + UARTFR) & FR_TXFF))
			break;
	}
	*(volatile uint32_t *)(uart_base + UARTDR) = (uint8_t)c;
}

void serial_puts(const char *s)
{
	if (!s)
		return;
	for (; *s; s++) {
		if (*s == '\n')
			serial_putc('\r');
		serial_putc(*s);
	}
}
