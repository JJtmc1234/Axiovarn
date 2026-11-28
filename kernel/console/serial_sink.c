// SPDX-License-Identifier: GPL-3.0-only
/* Registers the serial backend as an ax_console sink (polling RX).
 * Needs <ax/console.h> from L03-W01. RX is drained only by ax_serial_console_rx_service(). */
#include <ax/console.h>
#include "serial_console.h"

static void sink_write(struct ax_console_sink *s, const char *buf, size_t len)
{
	(void)s;
	ax_serial_console_write(buf, len);
}

static size_t sink_write_raw(struct ax_console_sink *s, const char *buf, size_t len)
{
	(void)s;
	return ax_serial_console_write_raw(buf, len);
}

static struct ax_console_sink serial_sink = {
	.name = "serial0",
	.flags = AX_CSINK_SERIAL | AX_CSINK_EARLY,
	.write = sink_write,
	.write_raw = sink_write_raw, /* for the tty: caller does its own CR LF */
	/* read_byte stays NULL: ax_serial_console_rx_service() is the only UART
	 * drain (one producer per source). Poll loop or ISR calls it. */
};

int ax_serial_console_init(void)
{
	ax_serial_console_reset();
	return ax_console_register(&serial_sink);
}
