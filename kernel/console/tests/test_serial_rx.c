// SPDX-License-Identifier: MIT
// AXT-SRC: ../serial_console.c ../serial_rx.c ../inring.c
/* serial_rx_service feeds the console ring with ax_conin_put. Host tested only. */
#include "axtest.h"
#include <ax/inring.h>
#include "serial_console.h"
#include "serial_hw.h"

static const char *rxin; static size_t rxn, rxi;
void ax_ser_putc(unsigned char c) { (void)c; }
int ax_ser_getc_nb(void) { return rxi < rxn ? (unsigned char)rxin[rxi++] : -1; }
void ax_ser_rx_irq_enable(int on) { (void)on; }

static void feed(const char *s, size_t n) { rxin = s; rxn = n; rxi = 0; }

AXT_TEST(ring_contents_translated)
{
	char out[512];
	ax_conin_init(); ax_serial_console_reset();
	feed("hi\r\n!", 5);
	AXT_ASSERT_EQ(ax_serial_console_rx_service(), 4);
	AXT_ASSERT_EQ(ax_conin_read(out, sizeof out), 4);
	AXT_ASSERT(!memcmp(out, "hi\n!", 4));
}
AXT_TEST(empty_after_drain)
{
	ax_conin_init(); ax_serial_console_reset();
	feed("", 0);
	AXT_ASSERT_EQ(ax_serial_console_rx_service(), 0);
	AXT_ASSERT_EQ(ax_conin_avail(), 0);
}
AXT_TEST(overflow_counted)
{
	static char big[400];
	memset(big, 'x', sizeof big);
	ax_conin_init(); ax_serial_console_reset();
	feed(big, sizeof big);
	ax_serial_console_rx_service();
	AXT_ASSERT_EQ(ax_conin_drops(), sizeof big - AX_RING_SIZE);
}
AXT_SUITE(serial_rx, ring_contents_translated, empty_after_drain, overflow_counted)
