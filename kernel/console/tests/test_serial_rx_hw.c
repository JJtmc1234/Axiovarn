// SPDX-License-Identifier: MIT
// AXT-SRC:
/* COM1 RX hardware glue through a port I/O stub. Host tested only. */
#define AXV_CONSOLE_HOST_TEST 1
#include "axtest.h"
#include "../serial_rx_hw.c"

static unsigned char lsr, rbr, ier;
static int data_reads, last_serial_putc = -1;
unsigned char inb(unsigned short p)
{
	if (p == 0x3F8 + 5) return lsr;
	if (p == 0x3F8 + 0) { data_reads++; lsr &= (unsigned char)~1; return rbr; }
	if (p == 0x3F8 + 1) return ier;
	return 0xFF;
}
void outb(unsigned short p, unsigned char v) { if (p == 0x3F8 + 1) ier = v; }
void serial_putc(char c) { last_serial_putc = (unsigned char)c; }

AXT_TEST(no_data) { lsr = 0x20; data_reads = 0; AXT_ASSERT_EQ(ax_ser_getc_nb(), -1); AXT_ASSERT_EQ(data_reads, 0); }
AXT_TEST(data_ready) { lsr = 0x21; rbr = 0xA5; AXT_ASSERT_EQ(ax_ser_getc_nb(), 0xA5); AXT_ASSERT_EQ(ax_ser_getc_nb(), -1); }
AXT_TEST(error_byte_still_read) { lsr = 0x21 | 0x08; rbr = 'x'; AXT_ASSERT_EQ(ax_ser_getc_nb(), 'x'); }
AXT_TEST(tx_is_raw_serial_putc) { ax_ser_putc('\n'); AXT_ASSERT_EQ(last_serial_putc, '\n'); }
AXT_TEST(irq_enable_sets_bit0_only) { ier = 0x02; ax_ser_rx_irq_enable(1); AXT_ASSERT_EQ(ier, 0x03); ax_ser_rx_irq_enable(0); AXT_ASSERT_EQ(ier, 0x02); }
AXT_SUITE(serial_rx_hw, no_data, data_ready, error_byte_still_read, tx_is_raw_serial_putc, irq_enable_sets_bit0_only)
