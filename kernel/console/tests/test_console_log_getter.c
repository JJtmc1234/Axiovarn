// SPDX-License-Identifier: MIT
// AXT-SRC: ../console.c ../console_log.c ../inring.c
/* Log glue with ax_log_get_sink() linked in (host tested only). */
#include "axtest.h"
#include <ax/console.h>
#include <ax/printk.h>

static ax_log_sink_t installed;
void ax_log_set_sink(ax_log_sink_t k) { installed = k; }

static char scap[16]; static size_t scapn;
static char fcap[16]; static size_t fcapn;
static void sw(struct ax_console_sink *s, const char *b, size_t n)
{ (void)s; memcpy(scap + scapn, b, n); scapn += n; }
static void fw(struct ax_console_sink *s, const char *b, size_t n)
{ (void)s; memcpy(fcap + fcapn, b, n); fcapn += n; }
static struct ax_console_sink SER = { .name = "ser", .flags = AX_CSINK_SERIAL, .write = sw };
static struct ax_console_sink FB = { .name = "fb", .flags = AX_CSINK_FB, .write = fw };

static int prev_calls;
static void prev_sink(char c) { prev_calls++; sw(&SER, &c, 1); /* prev writes serial */ }
static ax_log_sink_t current;                   /* what the getter returns */
ax_log_sink_t ax_log_get_sink(void) { return current ? current : installed; }

static void setup(void) {
	ax_console_init(); scapn = fcapn = 0; prev_calls = 0; installed = 0; current = prev_sink;
	ax_console_register(&SER); ax_console_register(&FB);
}
AXT_TEST(getter_chains_no_serial_dup) {
	setup();
	ax_console_log_attach();
	AXT_ASSERT(installed != 0 && installed != prev_sink);
	installed('a'); installed('b');
	AXT_ASSERT_EQ(prev_calls, 2);
	AXT_ASSERT_EQ(scapn, 2); AXT_ASSERT_MEM_EQ(scap, "ab", 2);
	AXT_ASSERT_EQ(fcapn, 2); AXT_ASSERT_MEM_EQ(fcap, "ab", 2);
}
AXT_TEST(getter_returns_null_all_sinks) {
	setup(); current = 0; installed = 0;        /* getter returns NULL */
	ax_console_log_attach();
	installed('z');
	AXT_ASSERT_EQ(prev_calls, 0);
	AXT_ASSERT_EQ(scapn, 1); AXT_ASSERT_EQ(fcapn, 1);
}
AXT_TEST(double_attach_via_getter_noop) {
	ax_log_sink_t first;
	setup();
	ax_console_log_attach();
	first = installed;
	current = 0;                                /* getter now returns our own sink */
	ax_console_log_attach();
	AXT_ASSERT(installed == first);
	installed('q');
	AXT_ASSERT_EQ(prev_calls, 1); AXT_ASSERT_EQ(scapn, 1); AXT_ASSERT_EQ(fcapn, 1);
}
AXT_SUITE(console_log_getter, getter_chains_no_serial_dup, getter_returns_null_all_sinks,
	double_attach_via_getter_noop)
