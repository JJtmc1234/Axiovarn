// SPDX-License-Identifier: GPL-3.0-only
#include "serial_console.h"
#include "serial_hw.h"

static int tx_last_cr;  /* previous TX byte was '\r' */
static int rx_last_cr;  /* previous RX byte was '\r' */

void ax_serial_console_reset(void)
{
	tx_last_cr = 0;
	rx_last_cr = 0;
}

void ax_serial_console_write(const char *buf, size_t len)
{
	for (size_t i = 0; i < len; i++) {
		unsigned char c = (unsigned char)buf[i];
		if (c == '\n' && !tx_last_cr)
			ax_ser_putc('\r');
		ax_ser_putc(c);
		tx_last_cr = (c == '\r');
	}
}

size_t ax_serial_console_write_raw(const char *buf, size_t len)
{
	/* Every byte goes out unchanged and nothing here reads tx_last_cr. Only
	 * afterwards is tx_last_cr set from the last raw byte, so a following
	 * cooked write does not turn a raw "\r" + "\n" into CR CR LF. */
	for (size_t i = 0; i < len; i++)
		ax_ser_putc((unsigned char)buf[i]);
	if (len)
		tx_last_cr = (buf[len - 1] == '\r');
	return len;
}

int ax_serial_console_read_byte(void)
{
	for (;;) {
		int c = ax_ser_getc_nb();
		if (c < 0)
			return -1;
		if (c == '\r') {
			rx_last_cr = 1;
			return '\n';
		}
		if (c == '\n' && rx_last_cr) {
			rx_last_cr = 0;
			continue;
		}
		rx_last_cr = 0;
		return c;
	}
}
