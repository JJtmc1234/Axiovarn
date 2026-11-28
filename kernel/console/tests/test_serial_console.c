// SPDX-License-Identifier: MIT
// AXT-SRC: ../serial_console.c
/* Serial console TX/RX translation. Host tested only. */
#include "axtest.h"
#include "serial_console.h"
#include "serial_hw.h"

static char txbuf[256]; static size_t txn;
static const char *rxin; static size_t rxn, rxi;
void ax_ser_putc(unsigned char c) { txbuf[txn++] = (char)c; }
int ax_ser_getc_nb(void) { return rxi < rxn ? (unsigned char)rxin[rxi++] : -1; }
void ax_ser_rx_irq_enable(int on) { (void)on; }

static void tx(const char *s, size_t n) { txn = 0; ax_serial_console_reset(); ax_serial_console_write(s, n); }
static int txis(const char *e) { return txn == strlen(e) && !memcmp(txbuf, e, txn); }
static void rx(const char *s, size_t n) { rxin = s; rxn = n; rxi = 0; ax_serial_console_reset(); }
#define RB() ax_serial_console_read_byte()

AXT_TEST(lf_to_crlf) { tx("a\nb", 3); AXT_ASSERT(txis("a\r\nb")); }
AXT_TEST(crlf_not_doubled) { tx("a\r\nb", 4); AXT_ASSERT(txis("a\r\nb")); }
AXT_TEST(double_lf) { tx("\n\n", 2); AXT_ASSERT(txis("\r\n\r\n")); }
AXT_TEST(empty) { tx("", 0); AXT_ASSERT_EQ(txn, 0); }
AXT_TEST(cr_state_across_calls) { tx("x\r", 2); ax_serial_console_write("\ny", 2); AXT_ASSERT(txis("x\r\ny")); }
AXT_TEST(nul_passthrough) { tx("a\0b", 3); AXT_ASSERT_EQ(txn, 3); AXT_ASSERT_EQ(txbuf[1], 0); }
AXT_TEST(raw_lf_stays_lf) { tx("", 0); AXT_ASSERT_EQ(ax_serial_console_write_raw("a\nb", 3), 3); AXT_ASSERT(txis("a\nb")); }
AXT_TEST(raw_ignores_prior_cr_state)
{
	tx("x\r", 2);                       /* cooked, leaves tx_last_cr set */
	txn = 0;
	ax_serial_console_write_raw("\n", 1);  /* raw LF unchanged, no CR added or removed */
	AXT_ASSERT(txis("\n"));
}
AXT_TEST(raw_then_cooked_no_double_cr)
{
	tx("", 0);
	ax_serial_console_write_raw("a\r", 2);
	ax_serial_console_write("\nb", 2);   /* last raw byte was CR: LF must not get another */
	AXT_ASSERT(txis("a\r\nb"));
}
AXT_TEST(raw_clears_cr_state)
{
	tx("x\r", 2);                       /* tx_last_cr = 1 */
	ax_serial_console_write_raw("y", 1); /* last raw byte not CR */
	txn = 0;
	ax_serial_console_write("\n", 1);
	AXT_ASSERT(txis("\r\n"));
}
AXT_TEST(raw_empty_keeps_state)
{
	tx("x\r", 2);
	ax_serial_console_write_raw("", 0);
	txn = 0;
	ax_serial_console_write("\n", 1);
	AXT_ASSERT(txis("\n"));
}
AXT_TEST(raw_binary) { tx("", 0); ax_serial_console_write_raw("\0\xff\r\n", 4); AXT_ASSERT_EQ(txn, 4); AXT_ASSERT_EQ((unsigned char)txbuf[1], 0xff); }
AXT_TEST(rx_empty) { rx("", 0); AXT_ASSERT_EQ(RB(), -1); }
AXT_TEST(rx_plain) { rx("ab", 2); AXT_ASSERT_EQ(RB(), 'a'); AXT_ASSERT_EQ(RB(), 'b'); AXT_ASSERT_EQ(RB(), -1); }
AXT_TEST(rx_cr_to_lf) { rx("\r", 1); AXT_ASSERT_EQ(RB(), '\n'); }
AXT_TEST(rx_crlf_single) { rx("\r\nx", 3); AXT_ASSERT_EQ(RB(), '\n'); AXT_ASSERT_EQ(RB(), 'x'); }
/* Known limitation: an LF typed right after Enter's CR is swallowed too. */
AXT_TEST(rx_bare_lf) { rx("\n\n", 2); AXT_ASSERT_EQ(RB(), '\n'); AXT_ASSERT_EQ(RB(), '\n'); }
AXT_TEST(rx_two_cr) { rx("\r\r", 2); AXT_ASSERT_EQ(RB(), '\n'); AXT_ASSERT_EQ(RB(), '\n'); }
AXT_TEST(rx_high_byte) { rx("\xff", 1); AXT_ASSERT_EQ(RB(), 0xff); }

AXT_SUITE(serial_console, raw_lf_stays_lf, raw_ignores_prior_cr_state, raw_then_cooked_no_double_cr,
	raw_clears_cr_state, raw_empty_keeps_state, raw_binary, lf_to_crlf, crlf_not_doubled, double_lf, empty, cr_state_across_calls,
	nul_passthrough, rx_empty, rx_plain, rx_cr_to_lf, rx_crlf_single, rx_bare_lf, rx_two_cr, rx_high_byte)
