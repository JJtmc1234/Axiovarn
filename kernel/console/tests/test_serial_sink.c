// SPDX-License-Identifier: MIT
// AXT-SRC: ../serial_sink.c ../serial_console.c ../serial_rx.c ../console.c ../inring.c
/* Serial sink registration: TX through the core, RX only via rx_service
 * (read_byte NULL so ax_console_poll never touches the UART). Host tested only. */
#include "axtest.h"
#include <ax/console.h>
#include <ax/inring.h>
#include "serial_console.h"
#include "serial_hw.h"

static char txbuf[64]; static size_t txn;
static const char *rxin; static size_t rxn, rxi, rx_calls;
void ax_ser_putc(unsigned char c) { txbuf[txn++] = (char)c; }
int ax_ser_getc_nb(void) { rx_calls++; return rxi < rxn ? (unsigned char)rxin[rxi++] : -1; }
void ax_ser_rx_irq_enable(int on) { (void)on; }

static void setup(void) { txn = 0; rx_calls = 0; ax_console_init(); AXT_ASSERT_EQ(ax_serial_console_init(), 0); }

AXT_TEST(registered) { setup(); AXT_ASSERT_EQ(ax_console_sink_count(), 1); }
AXT_TEST(write_through_core) { setup(); ax_console_write("a\nb", 3); AXT_ASSERT_EQ(txn, 4); AXT_ASSERT(!memcmp(txbuf, "a\r\nb", 4)); }
AXT_TEST(write_serial_is_raw)
{
	setup();
	AXT_ASSERT_EQ(ax_console_write_serial("a\nb", 3), 3);
	AXT_ASSERT_EQ(txn, 3);
	AXT_ASSERT(!memcmp(txbuf, "a\nb", 3));
}
AXT_TEST(write_serial_then_cooked_no_double_cr)
{
	setup();
	ax_console_write_serial("a\r", 2);
	ax_console_write("\nb", 2);
	AXT_ASSERT_EQ(txn, 4);
	AXT_ASSERT(!memcmp(txbuf, "a\r\nb", 4));
}
AXT_TEST(poll_does_not_touch_uart)
{
	setup(); rxin = "zz"; rxn = 2; rxi = 0;
	AXT_ASSERT_EQ(ax_console_poll(), 0);
	AXT_ASSERT_EQ(rx_calls, 0);
	AXT_ASSERT_EQ(ax_conin_avail(), 0);
}
AXT_TEST(rx_service_is_the_drain)
{
	char c;
	setup(); rxin = "q"; rxn = 1; rxi = 0;
	AXT_ASSERT_EQ(ax_serial_console_rx_service(), 1);
	AXT_ASSERT_EQ(ax_conin_read(&c, 1), 1);
	AXT_ASSERT_EQ(c, 'q');
}
AXT_SUITE(serial_sink, registered, write_through_core, write_serial_is_raw, write_serial_then_cooked_no_double_cr, poll_does_not_touch_uart, rx_service_is_the_drain)
