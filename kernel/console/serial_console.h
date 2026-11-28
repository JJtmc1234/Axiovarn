// SPDX-License-Identifier: GPL-3.0-only
/* Serial console backend. Provisional sink shape until W01's console.h lands. */
#ifndef AX_CONSOLE_SERIAL_CONSOLE_H
#define AX_CONSOLE_SERIAL_CONSOLE_H

#include <stddef.h>

/* TX: '\n' is sent as "\r\n"; an existing "\r\n" is not doubled (state is kept
 * across calls). */
void ax_serial_console_write(const char *buf, size_t len);

/* Raw TX for a tty that does its own CR LF (/dev/ttyS0): every byte unchanged,
 * LF stays LF, independent of tx_last_cr. Afterwards tx_last_cr is set from
 * the last byte sent, so a later cooked write after a raw "\r" does not send
 * CR CR LF. Returns len. */
size_t ax_serial_console_write_raw(const char *buf, size_t len);

/* RX: returns next input byte or -1 if none. Terminal Enter sends CR, which is
 * returned as '\n'; an LF immediately following a CR is swallowed. */
int ax_serial_console_read_byte(void);

/* Reset translation state (used by tests and on sink registration). */
void ax_serial_console_reset(void);


/* Register "serial0" with the console core (serial_sink.c). Returns AX_CON_*. */
int ax_serial_console_init(void);

/* Drain UART into the console input ring (ax_conin_put). Returns bytes taken. */
size_t ax_serial_console_rx_service(void);

#endif
