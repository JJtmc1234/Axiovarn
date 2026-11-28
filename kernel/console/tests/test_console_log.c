// SPDX-License-Identifier: MIT
// AXT-SRC: ../console.c ../console_log.c ../inring.c
/* Host test for console log glue (host tested only). */
#include "axtest.h"
#include <ax/console.h>
#include <ax/printk.h>

/* stub for kernel/core/printk.c: records the installed log sink */
static ax_log_sink_t installed;
void ax_log_set_sink(ax_log_sink_t k) { installed = k; }

static char cap[16]; static size_t capn;
static void w(struct ax_console_sink *s, const char *b, size_t n)
{ (void)s; memcpy(cap + capn, b, n); capn += n; }
static struct ax_console_sink B = { .name = "b", .flags = AX_CSINK_FB, .write = w };

AXT_TEST(log_attach) {
	ax_console_init(); capn = 0; ax_console_register(&B); installed = 0;
	ax_console_log_attach();
	AXT_ASSERT(installed != 0);
	installed('o'); installed('k');
	AXT_ASSERT_EQ(capn, 2); AXT_ASSERT_MEM_EQ(cap, "ok", 2);
}

static char scap[16]; static size_t scapn;
static void sw(struct ax_console_sink *s, const char *b, size_t n)
{ (void)s; memcpy(scap + scapn, b, n); scapn += n; }
static struct ax_console_sink SER = { .name = "ser", .flags = AX_CSINK_SERIAL, .write = sw };
static int prev_calls; static char prevbuf[16];
static void prev_sink(char c) { prevbuf[prev_calls++] = c; sw(&SER, &c, 1); /* prev writes serial */ }
static void setup(void) {
	ax_console_init(); capn = 0; scapn = 0; prev_calls = 0; installed = 0;
	ax_console_register(&SER); ax_console_register(&B);
}
AXT_TEST(chained_no_serial_dup) {
	setup();
	ax_console_log_attach_with_prev(prev_sink);
	AXT_ASSERT(installed != 0);
	installed('a'); installed('b');
	AXT_ASSERT_EQ(prev_calls, 2);
	AXT_ASSERT_EQ(scapn, 2); AXT_ASSERT_MEM_EQ(scap, "ab", 2);   /* once each */
	AXT_ASSERT_EQ(capn, 2); AXT_ASSERT_MEM_EQ(cap, "ab", 2);     /* fb gets all */
}
AXT_TEST(null_prev_all_sinks) {
	setup();
	ax_console_log_attach_with_prev(NULL);
	installed('z');
	AXT_ASSERT_EQ(scapn, 1); AXT_ASSERT_EQ(capn, 1);
	AXT_ASSERT_EQ(prev_calls, 0);
}
AXT_TEST(double_attach_noop) {
	ax_log_sink_t first;
	setup();
	ax_console_log_attach_with_prev(prev_sink);
	first = installed;
	ax_console_log_attach_with_prev(first);   /* what a getter would return */
	AXT_ASSERT(installed == first);
	installed('q');                           /* must not recurse or loop */
	AXT_ASSERT_EQ(prev_calls, 1); AXT_ASSERT_EQ(scapn, 1); AXT_ASSERT_EQ(capn, 1);
}
AXT_TEST(write_nonserial) {
	setup();
	AXT_ASSERT_EQ(ax_console_write_nonserial("xy", 2), 2);
	AXT_ASSERT_EQ(scapn, 0); AXT_ASSERT_EQ(capn, 2);
}
AXT_SUITE(console_log, log_attach, chained_no_serial_dup, null_prev_all_sinks,
	double_attach_noop, write_nonserial)
