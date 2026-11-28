// SPDX-License-Identifier: MIT
// AXT-SRC: ../console.c ../inring.c
/* Host test for console core (host tested only). */
#include "axtest.h"
#include <ax/console.h>
#include <sys/prctl.h>

/* A crashing test must never leave a coredump (desktop crash notifications). */
__attribute__((constructor(101))) static void ax_nodump(void) { prctl(PR_SET_DUMPABLE, 0); }

static char cap[2][128]; static size_t capn[2];
static void w(struct ax_console_sink *s, const char *b, size_t n)
{ int i = (int)(size_t)s->priv; memcpy(cap[i] + capn[i], b, n); capn[i] += n; }
static const char *rin; 
static int rb(struct ax_console_sink *s) { (void)s; return (rin && *rin) ? (unsigned char)*rin++ : -1; }

static struct ax_console_sink A = { .name = "a", .flags = AX_CSINK_SERIAL, .write = w, .priv = (void *)0, .read_byte = rb };
static struct ax_console_sink B = { .name = "b", .flags = AX_CSINK_FB, .write = w, .priv = (void *)1 };

static void reset(void) { ax_console_init(); capn[0] = capn[1] = 0; rin = 0; }

/* Must stay first in the suite: runs before any ax_console_init() call. */
AXT_TEST(emerg_nonserial_before_init) {
	ax_console_emergency_write_nonserial("x", 1);   /* static state only: must not crash */
	ax_console_emergency_write("x", 1);
	AXT_ASSERT_EQ(capn[0] + capn[1], 0);
}
AXT_TEST(register_and_count) {
	reset();
	AXT_ASSERT_EQ(ax_console_register(&A), AX_CON_OK);
	AXT_ASSERT_EQ(ax_console_register(&B), AX_CON_OK);
	AXT_ASSERT_EQ(ax_console_sink_count(), 2);
}
AXT_TEST(register_errors) {
	struct ax_console_sink bad = { .name = "bad" };
	reset();
	AXT_ASSERT_EQ(ax_console_register(&A), AX_CON_OK);
	AXT_ASSERT_EQ(ax_console_register(&A), AX_CON_EEXIST);
	AXT_ASSERT_EQ(ax_console_register(&bad), AX_CON_EINVAL);
	AXT_ASSERT_EQ(ax_console_register(NULL), AX_CON_EINVAL);
}
AXT_TEST(fanout) {
	reset(); ax_console_register(&A); ax_console_register(&B);
	AXT_ASSERT_EQ(ax_console_write("abc", 3), 3);
	ax_console_puts("de");
	AXT_ASSERT_EQ(capn[0], 5); AXT_ASSERT_EQ(capn[1], 5);
	AXT_ASSERT_MEM_EQ(cap[0], "abcde", 5); AXT_ASSERT_MEM_EQ(cap[1], "abcde", 5);
}
AXT_TEST(unregister) {
	reset(); ax_console_register(&A); ax_console_register(&B);
	AXT_ASSERT_EQ(ax_console_unregister(&A), AX_CON_OK);
	AXT_ASSERT_EQ(ax_console_unregister(&A), AX_CON_ENOENT);
	ax_console_write("x", 1);
	AXT_ASSERT_EQ(capn[0], 0); AXT_ASSERT_EQ(capn[1], 1);
}
AXT_TEST(registry_full) {
	static struct ax_console_sink many[AX_CONSOLE_MAX_SINKS + 1];
	reset();
	for (int i = 0; i < AX_CONSOLE_MAX_SINKS; i++) {
		many[i] = (struct ax_console_sink){ .name = "m", .write = w };
		AXT_ASSERT_EQ(ax_console_register(&many[i]), AX_CON_OK);
	}
	many[AX_CONSOLE_MAX_SINKS] = (struct ax_console_sink){ .name = "m", .write = w };
	AXT_ASSERT_EQ(ax_console_register(&many[AX_CONSOLE_MAX_SINKS]), AX_CON_EFULL);
}
AXT_TEST(emergency_write) {
	reset(); ax_console_register(&B);
	ax_console_emergency_write("PANIC", 5);
	AXT_ASSERT_EQ(capn[1], 5); AXT_ASSERT_MEM_EQ(cap[1], "PANIC", 5);
}
AXT_TEST(emerg_nonserial_skips_serial) {
	reset(); ax_console_register(&A); ax_console_register(&B);   /* A serial, B fb */
	ax_console_emergency_write_nonserial("PANIC", 5);
	AXT_ASSERT_EQ(capn[0], 0);                                   /* serial got nothing */
	AXT_ASSERT_EQ(capn[1], 5); AXT_ASSERT_MEM_EQ(cap[1], "PANIC", 5);
}
AXT_TEST(emerg_nonserial_noop_cases) {
	reset();
	ax_console_emergency_write_nonserial("x", 1);                /* no sinks */
	ax_console_register(&B);
	ax_console_emergency_write_nonserial(NULL, 3);
	ax_console_emergency_write_nonserial("x", 0);
	AXT_ASSERT_EQ(capn[0] + capn[1], 0);
}
AXT_TEST(emerg_plain_unchanged) {
	reset(); ax_console_register(&A); ax_console_register(&B);
	ax_console_emergency_write("Z", 1);
	AXT_ASSERT_EQ(capn[0], 1); AXT_ASSERT_EQ(capn[1], 1);        /* both, serial included */
}
AXT_TEST(emergency_before_init_registered) {
	reset();
	ax_console_emergency_write("x", 1);   /* no sinks: must not crash */
	AXT_ASSERT_EQ(capn[0] + capn[1], 0);
}
AXT_TEST(poll_and_read) {
	char out[8];
	reset(); ax_console_register(&A);
	rin = "hi";
	AXT_ASSERT_EQ(ax_console_poll(), 2);
	AXT_ASSERT_EQ(ax_console_input_avail(), 2);
	AXT_ASSERT_EQ(ax_console_read(out, sizeof out, AX_CREAD_NONBLOCK), 2);
	AXT_ASSERT_MEM_EQ(out, "hi", 2);
}
AXT_TEST(read_nonblock_empty) {
	char out[4];
	reset();
	AXT_ASSERT_EQ(ax_console_read(out, sizeof out, AX_CREAD_NONBLOCK), AX_CON_EAGAIN);
}
AXT_TEST(push_sources) {
	char out[8]; uint8_t k = 'k', s = 's';
	reset();
	AXT_ASSERT_EQ(ax_console_input_push(AX_CONIN_KBD, &k, 1), 1);
	AXT_ASSERT_EQ(ax_console_input_push(AX_CONIN_SERIAL, &s, 1), 1);
	AXT_ASSERT_EQ(ax_console_read(out, sizeof out, AX_CREAD_NONBLOCK), 2);
}
static int stuck(struct ax_console_sink *s) { (void)s; return 'x'; }
AXT_TEST(poll_bounded) {
	static struct ax_console_sink S = { .name = "s", .flags = AX_CSINK_SERIAL, .write = w, .read_byte = stuck };
	reset(); ax_console_register(&S);
	AXT_ASSERT(ax_console_poll() <= AX_CONSOLE_POLL_MAX);   /* returns, no hang */
}
AXT_TEST(input_claim) {
	char out[4]; uint8_t c = 'a';
	reset();
	AXT_ASSERT_EQ(ax_console_input_claimed(), 0);
	AXT_ASSERT_EQ(ax_console_input_claim(), 0);
	AXT_ASSERT_EQ(ax_console_input_claimed(), 1);
	AXT_ASSERT_EQ(ax_console_input_claim(), -1);     /* second claim refused */
	ax_console_input_push(AX_CONIN_KBD, &c, 1);
	AXT_ASSERT_EQ(ax_console_read(out, sizeof out, AX_CREAD_NONBLOCK), 1); /* read still works */
	ax_console_input_release();
	AXT_ASSERT_EQ(ax_console_input_claimed(), 0);
	AXT_ASSERT_EQ(ax_console_input_claim(), 0);      /* claimable again */
}
AXT_TEST(input_claim_reset_by_init) {
	reset(); ax_console_input_claim();
	reset();
	AXT_ASSERT_EQ(ax_console_input_claimed(), 0);
}
AXT_TEST(poll_unaffected_by_claim) {
	reset(); ax_console_register(&A); ax_console_input_claim();
	rin = "q";
	AXT_ASSERT_EQ(ax_console_poll(), 1);
}
static size_t raw_n; static char rawbuf[16];
static size_t wr(struct ax_console_sink *k, const char *b, size_t n) { (void)k; memcpy(rawbuf + raw_n, b, n); raw_n += n; return n; }
AXT_TEST(write_serial_raw) {
	static struct ax_console_sink R = { .name = "r", .flags = AX_CSINK_SERIAL, .write = w, .write_raw = wr, .priv = (void *)0 };
	static struct ax_console_sink N = { .name = "n", .flags = AX_CSINK_SERIAL, .write = w, .priv = (void *)0 };  /* no write_raw */
	reset(); raw_n = 0;
	ax_console_register(&R); ax_console_register(&N); ax_console_register(&B);
	AXT_ASSERT_EQ(ax_console_write_serial("a\nb", 3), 3);
	AXT_ASSERT_EQ(raw_n, 3); AXT_ASSERT_MEM_EQ(rawbuf, "a\nb", 3);   /* raw: LF kept */
	AXT_ASSERT_EQ(capn[0], 0); AXT_ASSERT_EQ(capn[1], 0);          /* write() not used */
}
AXT_TEST(write_serial_none) {
	reset(); ax_console_register(&B);
	AXT_ASSERT_EQ(ax_console_write_serial("x", 1), 0);
}
AXT_TEST(read_src_isolated) {
	char out[4]; uint8_t k = 'k', s = 's';
	reset();
	ax_console_input_push(AX_CONIN_KBD, &k, 1);
	ax_console_input_push(AX_CONIN_SERIAL, &s, 1);
	AXT_ASSERT_EQ(ax_console_read_serial(out, sizeof out, AX_CREAD_NONBLOCK), 1);
	AXT_ASSERT_EQ(out[0], 's');
	AXT_ASSERT_EQ(ax_console_read_serial(out, sizeof out, AX_CREAD_NONBLOCK), AX_CON_EAGAIN);
	AXT_ASSERT_EQ(ax_console_read_src(AX_CONIN_KBD, out, sizeof out, AX_CREAD_NONBLOCK), 1);
	AXT_ASSERT_EQ(out[0], 'k');
	AXT_ASSERT_EQ(ax_console_read_src((enum ax_conin_src)9, out, sizeof out, AX_CREAD_NONBLOCK), AX_CON_EINVAL);
}
AXT_TEST(claim_per_source) {
	reset();
	AXT_ASSERT_EQ(ax_console_input_claim_src(AX_CONIN_SERIAL), 0);
	AXT_ASSERT_EQ(ax_console_input_claim_src(AX_CONIN_SERIAL), -1);
	AXT_ASSERT_EQ(ax_console_input_claimed_src(AX_CONIN_SERIAL), 1);
	AXT_ASSERT_EQ(ax_console_input_claimed_src(AX_CONIN_KBD), 0);
	AXT_ASSERT_EQ(ax_console_input_claimed(), 1);          /* any source held */
	AXT_ASSERT_EQ(ax_console_input_claim(), -1);           /* global fails if any held */
	AXT_ASSERT_EQ(ax_console_input_claim_src(AX_CONIN_KBD), 0);
	ax_console_input_release_src(AX_CONIN_SERIAL);
	AXT_ASSERT_EQ(ax_console_input_claimed_src(AX_CONIN_SERIAL), 0);
	ax_console_input_release_src(AX_CONIN_KBD);
	AXT_ASSERT_EQ(ax_console_input_claimed(), 0);
}
AXT_TEST(global_claim_blocks_sources) {
	reset();
	AXT_ASSERT_EQ(ax_console_input_claim(), 0);
	AXT_ASSERT_EQ(ax_console_input_claimed_src(AX_CONIN_SERIAL), 1);
	AXT_ASSERT_EQ(ax_console_input_claimed_src(AX_CONIN_KBD), 1);
	AXT_ASSERT_EQ(ax_console_input_claim_src(AX_CONIN_SERIAL), -1);
	ax_console_input_release();
	AXT_ASSERT_EQ(ax_console_input_claimed(), 0);
	AXT_ASSERT_EQ(ax_console_input_claim_src(AX_CONIN_SERIAL), 0);
}
AXT_SUITE(console_core, emerg_nonserial_before_init, emerg_nonserial_skips_serial,
	emerg_nonserial_noop_cases, emerg_plain_unchanged, register_and_count, register_errors, fanout, unregister,
	registry_full, emergency_write, emergency_before_init_registered,
	poll_and_read, read_nonblock_empty, push_sources, poll_bounded, input_claim, input_claim_reset_by_init, poll_unaffected_by_claim,
	write_serial_raw, write_serial_none, read_src_isolated, claim_per_source, global_claim_blocks_sources)
