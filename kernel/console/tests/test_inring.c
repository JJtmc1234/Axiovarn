// SPDX-License-Identifier: MIT
// AXT-SRC: ../inring.c
/* Host test for kernel/console/inring.c + input.c. Host tested only. */
#include "axtest.h"
#include <ax/inring.h>

static int wakes, waits;
static void on_wake(void) { wakes++; }
static void on_wait(void) { waits++; ax_conin_put(AX_CONIN_SERIAL, 'z'); }
static void fresh(void) { ax_conin_init(); wakes = waits = 0; }

AXT_TEST(empty_read) { fresh(); uint8_t b[8]; AXT_ASSERT_EQ(ax_conin_read(b, 8), 0); }

AXT_TEST(read_order) {
	fresh(); uint8_t b[8];
	ax_conin_put(AX_CONIN_SERIAL, 'a'); ax_conin_put(AX_CONIN_SERIAL, 'b');
	AXT_ASSERT_EQ(ax_conin_avail(), 2);
	AXT_ASSERT_EQ(ax_conin_read(b, 1), 1); AXT_ASSERT_EQ(b[0], 'a');
	AXT_ASSERT_EQ(ax_conin_read(b, 8), 1); AXT_ASSERT_EQ(b[0], 'b');
}

AXT_TEST(overflow_drop_newest) {
	fresh(); uint8_t b[600]; int ok = 0;
	for (unsigned i = 0; i < AX_RING_SIZE + 10; i++) ok += ax_conin_put(AX_CONIN_KBD, (uint8_t)i);
	AXT_ASSERT_EQ(ok, AX_RING_SIZE);
	AXT_ASSERT_EQ(ax_conin_drops(), 10);
	AXT_ASSERT_EQ(ax_conin_read(b, sizeof b), AX_RING_SIZE);
	for (unsigned i = 0; i < AX_RING_SIZE; i++) AXT_ASSERT_EQ(b[i], (uint8_t)i);
}

AXT_TEST(wraparound) {
	fresh();
	for (unsigned i = 0; i < 5000; i++) {
		uint8_t c = (uint8_t)(i * 7), r = 0;
		AXT_ASSERT(ax_conin_put(AX_CONIN_SERIAL, c));
		AXT_ASSERT_EQ(ax_conin_read(&r, 1), 1); AXT_ASSERT_EQ(r, c);
	}
}

AXT_TEST(round_robin_fair) {
	fresh(); uint8_t b[4];
	for (int i = 0; i < 100; i++) ax_conin_put(AX_CONIN_SERIAL, 's');
	ax_conin_put(AX_CONIN_KBD, 'k');
	ax_conin_read(b, 4);
	AXT_ASSERT(memchr(b, 'k', 4) != NULL);
}

AXT_TEST(bad_source_rejected) { fresh(); AXT_ASSERT_EQ(ax_conin_put((enum ax_conin_src)7, 'x'), 0); }
AXT_TEST(zero_len_blocking) { fresh(); uint8_t b; AXT_ASSERT_EQ(ax_conin_read_blocking(&b, 0), 0); }

AXT_TEST(hooks) {
	fresh(); uint8_t b[2];
	struct ax_conin_hooks h = { on_wait, on_wake };
	ax_conin_set_hooks(&h);
	ax_conin_put(AX_CONIN_KBD, 'q');
	AXT_ASSERT_EQ(wakes, 1);
	ax_conin_read(b, 1);
	AXT_ASSERT_EQ(ax_conin_read_blocking(b, 1), 1);
	AXT_ASSERT_EQ(b[0], 'z'); AXT_ASSERT_EQ(waits, 1);
	ax_conin_set_hooks(0);
}

AXT_TEST(read_src_isolated) {
	fresh(); uint8_t b[8];
	ax_conin_put(AX_CONIN_SERIAL, 'a'); ax_conin_put(AX_CONIN_KBD, 'K');
	ax_conin_put(AX_CONIN_SERIAL, 'b'); ax_conin_put(AX_CONIN_KBD, 'L');
	AXT_ASSERT_EQ(ax_conin_avail_src(AX_CONIN_SERIAL), 2);
	AXT_ASSERT_EQ(ax_conin_avail_src(AX_CONIN_KBD), 2);
	AXT_ASSERT_EQ(ax_conin_read_src(AX_CONIN_SERIAL, b, 8), 2);
	AXT_ASSERT_MEM_EQ(b, "ab", 2);
	/* kbd ring untouched by the serial drain */
	AXT_ASSERT_EQ(ax_conin_avail_src(AX_CONIN_KBD), 2);
	AXT_ASSERT_EQ(ax_conin_avail_src(AX_CONIN_SERIAL), 0);
	AXT_ASSERT_EQ(ax_conin_read_src(AX_CONIN_KBD, b, 1), 1);
	AXT_ASSERT_EQ(b[0], 'K');
	AXT_ASSERT_EQ(ax_conin_avail(), 1);
}

AXT_TEST(read_src_partial_and_empty) {
	fresh(); uint8_t b[8];
	AXT_ASSERT_EQ(ax_conin_read_src(AX_CONIN_KBD, b, 8), 0);
	for (int i = 0; i < 5; i++) ax_conin_put(AX_CONIN_SERIAL, (uint8_t)('0' + i));
	AXT_ASSERT_EQ(ax_conin_read_src(AX_CONIN_SERIAL, b, 3), 3);
	AXT_ASSERT_MEM_EQ(b, "012", 3);
	AXT_ASSERT_EQ(ax_conin_read_src(AX_CONIN_SERIAL, b, 0), 0);
	AXT_ASSERT_EQ(ax_conin_avail_src(AX_CONIN_SERIAL), 2);
}

AXT_TEST(read_src_bad_source) {
	fresh(); uint8_t b[2];
	AXT_ASSERT_EQ(ax_conin_read_src((enum ax_conin_src)9, b, 2), 0);
	AXT_ASSERT_EQ(ax_conin_avail_src((enum ax_conin_src)9), 0);
}

AXT_TEST(read_all_still_round_robin_after_src_read) {
	fresh(); uint8_t b[8];
	ax_conin_put(AX_CONIN_SERIAL, 's'); ax_conin_put(AX_CONIN_KBD, 'k');
	ax_conin_put(AX_CONIN_SERIAL, 't'); ax_conin_put(AX_CONIN_KBD, 'l');
	AXT_ASSERT_EQ(ax_conin_read_src(AX_CONIN_SERIAL, b, 1), 1);
	AXT_ASSERT_EQ(ax_conin_read(b, 8), 3);
	AXT_ASSERT(memchr(b, 'k', 3) && memchr(b, 'l', 3) && memchr(b, 't', 3));
}

static int kbd_first;
static void wait_other_then_target(void)
{
	waits++;
	if (!kbd_first) { kbd_first = 1; ax_conin_put(AX_CONIN_KBD, 'k'); }
	else ax_conin_put(AX_CONIN_SERIAL, 's');
}

AXT_TEST(read_src_blocking) {
	fresh(); kbd_first = 0; uint8_t b[2];
	struct ax_conin_hooks h = { wait_other_then_target, 0 };
	ax_conin_set_hooks(&h);
	/* first wait() delivers a kbd byte: serial read must keep waiting */
	AXT_ASSERT_EQ(ax_conin_read_src_blocking(AX_CONIN_SERIAL, b, 2), 1);
	AXT_ASSERT_EQ(b[0], 's'); AXT_ASSERT_EQ(waits, 2);
	AXT_ASSERT_EQ(ax_conin_avail_src(AX_CONIN_KBD), 1);
	AXT_ASSERT_EQ(ax_conin_read_src_blocking(AX_CONIN_KBD, b, 0), 0);
	AXT_ASSERT_EQ(ax_conin_read_src_blocking((enum ax_conin_src)9, b, 2), 0);
	ax_conin_set_hooks(0);
}

AXT_SUITE(console_inring, empty_read, read_order, overflow_drop_newest, wraparound,
	round_robin_fair, read_src_isolated, read_src_partial_and_empty,
	read_src_bad_source, read_src_blocking, read_all_still_round_robin_after_src_read, bad_source_rejected, zero_len_blocking, hooks)
