// SPDX-License-Identifier: GPL-3.0-only
/* Serial RX service: drains the UART and feeds W09's per-source ring with
 * ax_conin_put(AX_CONIN_SERIAL, c) (L03 decision). Call from the COM1 ISR
 * once L04's irq.h exists, or from a poll loop. Use exactly ONE context for
 * this source (single producer). Do not also let ax_console_poll() drain the
 * sink's read_byte for the same UART. Applies the CR->LF RX translation. */
#include <ax/inring.h>
#include "serial_console.h"

size_t ax_serial_console_rx_service(void)
{
	size_t n = 0;
	int c;

	while ((c = ax_serial_console_read_byte()) >= 0) {
		ax_conin_put(AX_CONIN_SERIAL, (uint8_t)c); /* full ring: dropped, counted */
		n++;
	}
	return n;
}
