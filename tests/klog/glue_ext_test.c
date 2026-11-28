/* SPDX-License-Identifier: MIT */
/* Independent host tests for the klog glue (kernel/log/klog.c, klog_fmt.c): cursor reads,
 * slow reader, level filters, reentrancy, panic path, formatter edges, hostile input.
 * HOST ONLY, NOT run in QEMU. W01's own tests are tests/klog/glue_test.c; this file
 * does not replace them. Expected results come from docs/klog-design.md and klog.h. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <limits.h>
#include <ax/klog.h>
#include "json_check.h"
#include "nodump.h"

static ax_log_sink_t cur;
static char serial[65536];
static unsigned slen;
static int use_reentrant;
static void reentrant_serial(char c);
static void serial_sink(char c)
{
	if (slen < sizeof serial - 1) serial[slen++] = c;
	serial[slen] = 0;
	if (use_reentrant) reentrant_serial(c);
}
static void clear_serial(void) { slen = 0; serial[0] = 0; }
void ax_log_set_sink(ax_log_sink_t s) { cur = s ? s : serial_sink; }
ax_log_sink_t ax_log_get_sink(void) { return cur; }

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static u64 clk;
static u64 fake_clock(void) { return clk += 1000; }
static void say(const char *s) { while (*s) cur(*s++); }

/* count lines in serial that contain needle */
static int count_lines(const char *needle)
{
	int n = 0;
	for (const char *p = serial; (p = strstr(p, needle)); p++) n++;
	return n;
}

/* Drain every record from cursor c; returns number read, validates each JSON line. */
static int drain_json(u64 *c, int validate, u64 *last_seq)
{
	char b[1024]; struct obj o; int n = 0, r;
	while ((r = klog_read(c, b, sizeof b, KLOG_JSON)) > 0) {
		n++;
		if (validate) {
			CHECK(!parse_line(b, &o));
			CHECK(o.n > 0 && !strcmp(o.kv[0].key, "v"));
			const struct kv *s = get(&o, "seq");
			if (s && last_seq) { CHECK(!*last_seq || s->num == *last_seq + 1); *last_seq = s->num; }
		}
	}
	return n;
}

static void test_cursor(void)
{
	char b[512], small[8];
	u64 c = 0;
	CHECK(klog_read(&c, b, sizeof b, KLOG_JSON) == 0 && c <= klog_first_seq());   /* empty: nothing; cursor 0 may resync to first (1) per klog.h */
	klog_write(KLOG_INFO, "t", "one");
	klog_write(KLOG_WARN, "t", "two");
	/* cursor 0 means "from the oldest" */
	CHECK(klog_read(&c, b, sizeof b, KLOG_JSON) > 0 && strstr(b, "\"msg\":\"one\"") && c == 2);
	/* too-small buffer: -1, cursor kept, then a big enough buffer returns the SAME record */
	u64 before = c;
	CHECK(klog_read(&c, small, sizeof small, KLOG_JSON) == -1 && c == before);
	CHECK(klog_read(&c, small, sizeof small, KLOG_TEXT) == -1 && c == before);
	CHECK(klog_read(&c, b, sizeof b, KLOG_JSON) > 0 && strstr(b, "\"msg\":\"two\"") && c == before + 1);
	CHECK(klog_read(&c, b, sizeof b, KLOG_JSON) == 0 && c == before + 1);   /* caught up */
	/* later records arrive for the same cursor */
	klog_write(KLOG_INFO, "t", "three");
	CHECK(klog_read(&c, b, sizeof b, KLOG_TEXT) > 0 && strstr(b, "three") && b[strlen(b) - 1] == '\n');
	/* bad arguments never crash */
	CHECK(klog_read(NULL, b, sizeof b, KLOG_JSON) == -1);
	CHECK(klog_read(&c, NULL, 10, KLOG_JSON) == -1);
	CHECK(klog_read(&c, b, 0, KLOG_JSON) == -1);
	/* two independent readers do not disturb each other */
	u64 a = 0, d = 0;
	int na = drain_json(&a, 1, NULL), nd = drain_json(&d, 1, NULL);
	CHECK(na == nd && na == 3 && a == d);
	/* cursor far in the future: nothing, no crash, cursor not moved */
	u64 f = 1000000;
	CHECK(klog_read(&f, b, sizeof b, KLOG_JSON) == 0 && f == 1000000);
}

static void test_slow_reader_and_wrap(void)
{
	char b[512];
	u64 slow = 1, last = 0;
	u64 dropped0 = klog_dropped();
	for (int i = 0; i < 1000; i++) klog_write(KLOG_INFO, "wrap", "rec %d", i);
	CHECK(klog_dropped() > dropped0);
	CHECK(klog_next_seq() - klog_first_seq() == 256);           /* KLOG_SLOTS */
	/* the slow reader is far behind: it must jump to the oldest, seq contiguous from there */
	CHECK(klog_read(&slow, b, sizeof b, KLOG_JSON) > 0);
	struct obj o; CHECK(!parse_line(b, &o));
	CHECK(get(&o, "seq")->num == klog_first_seq());             /* gap is visible: seq jumped */
	CHECK(get(&o, "seq")->num > 2);
	slow = 1;
	CHECK(drain_json(&slow, 1, &last) == 256);
	CHECK(slow == klog_next_seq());
	/* dropped is consistent with the sequence: everything ever written minus what is held */
	CHECK(klog_dropped() == klog_next_seq() - 1 - 256);
}

static void test_levels(void)
{
	u64 c = klog_next_seq();
	char b[512];
	clear_serial();
	klog_set_store_level(KLOG_WARN);
	klog_set_console_level(KLOG_ERR);
	klog_write(KLOG_ERR, "lv", "e");
	klog_write(KLOG_WARN, "lv", "w");
	klog_write(KLOG_INFO, "lv", "i");
	klog_write(KLOG_DEBUG, "lv", "d");
	CHECK(klog_next_seq() == c + 2);                            /* only err and warn stored */
	CHECK(count_lines("[ERR] e") == 1 && !strstr(serial, "[WARN]") && !strstr(serial, "[INFO]"));
	/* printk tee stores printk lines only when the store level admits INFO */
	say("printk while store=WARN\n");
	CHECK(klog_next_seq() == c + 2);
	CHECK(strstr(serial, "printk while store=WARN"));           /* but it still reaches the console */
	klog_set_store_level(KLOG_DEBUG);
	say("printk while store=DEBUG\n");
	CHECK(klog_next_seq() == c + 3);
	klog_set_console_level(KLOG_DEBUG);
	/* out-of-range level is not stored as garbage */
	u64 s = klog_next_seq();
	klog_write(99, "lv", "bad level");
	klog_write(-3, "lv", "neg level");
	u64 r = s;
	for (int i = 0; i < 2; i++) {
		struct obj o;
		CHECK(klog_read(&r, b, sizeof b, KLOG_JSON) > 0 && !parse_line(b, &o));
		CHECK(get(&o, "lvl") && get(&o, "lvl")->is_str);
	}
}

/* An interrupt handler can call klog_write while the console path of another klog_write is
 * mid-line. Model it: the underlying serial sink logs once when it sees '[' (start of "[ERR] ..."). */
static int reenter_armed;
static void reentrant_serial(char c)
{
	if (reenter_armed && c == '[') {
		reenter_armed = 0;
		klog_write(KLOG_INFO, "irq", "inner");
	}
}

static void test_reentrancy(void)
{
	/* Re-run init state: a fresh tee whose previous sink is the reentrant one is not possible
	 * (klog_init is idempotent), so the reentrant behaviour lives in serial_sink via a switch. */
	char b[512];
	u64 c = klog_next_seq();
	clear_serial();
	reenter_armed = 1;
	use_reentrant = 1;
	klog_write(KLOG_ERR, "re", "outer msg");
	use_reentrant = 0;
	/* Expected: the outer record and the inner record, nothing else. A third record would be
	 * klog's own console echo being re-recorded as a printk line after the inner call
	 * cleared the in_emit guard. */
	CHECK(klog_next_seq() == c + 2);
	u64 r = c;
	while (klog_read(&r, b, sizeof b, KLOG_JSON) > 0)
		CHECK(!strstr(b, "\"sub\":\"printk\""));
	CHECK(strstr(serial, "outer msg"));
	if (getenv("KLOG_TEST_VERBOSE")) { u64 q = c; while (klog_read(&q, b, sizeof b, KLOG_JSON) > 0) fputs(b, stdout); printf("serial=[%s]\n", serial); }
}

static void test_tee_dedup(void)
{
	u64 c = klog_next_seq();
	char b[512];
	clear_serial();
	klog_write(KLOG_ERR, "dd", "echo me");
	CHECK(klog_next_seq() == c + 1);                            /* console echo is not teed back */
	CHECK(count_lines("[ERR] echo me") == 1);
	/* printk lines: CR is dropped, empty line is not recorded, long line is cut not overflowed */
	say("a\r\n");
	say("\n");
	CHECK(klog_next_seq() == c + 2);
	u64 r = c + 1;
	CHECK(klog_read(&r, b, sizeof b, KLOG_JSON) > 0 && strstr(b, "\"msg\":\"a\""));
	char big[600]; memset(big, 'Q', sizeof big - 2); big[sizeof big - 2] = '\n'; big[sizeof big - 1] = 0;
	say(big);
	struct obj o;
	CHECK(klog_read(&r, b, sizeof b, KLOG_JSON) > 0 && !parse_line(b, &o));
	CHECK(strlen(get(&o, "msg")->str) <= KLOG_MSG_MAX - 1);
	CHECK(count_lines("QQQQ") >= 1);                            /* console still got the whole line */
	CHECK(strlen(serial) >= 598);
}

static void test_panic(void)
{
	char b[512];
	clear_serial();
	klog_set_store_level(KLOG_ERR);          /* panic ignores thresholds */
	klog_set_console_level(KLOG_ERR);
	for (int i = 0; i < 40; i++) klog_write(KLOG_ERR, "pn", "pre %d", i);
	clear_serial();
	u64 next = klog_next_seq();
	/* call through a va_list wrapper like ax_panic would */
	void wrapper(const char *fmt, ...) { va_list ap; va_start(ap, fmt); klog_panic(fmt, ap); va_end(ap); }
	wrapper("oops \"%s\" code=%d", "quoted\\", 7);
	CHECK(klog_next_seq() == next + 1);                         /* exactly one record added */
	CHECK(strstr(serial, "klog tail:\n") == serial);
	int lines = 0; for (const char *p = serial; *p; p++) lines += *p == '\n';
	CHECK(lines == 1 + 16);                                     /* header + 16 tail lines */
	CHECK(strstr(serial, "oops \"quoted\\\" code=7"));
	CHECK(strstr(serial, "pre 39") && !strstr(serial, "pre 23\n"));   /* tail is the NEWEST 16, ends at panic */
	/* the panic record is stored as level panic and is valid JSON */
	u64 r = next; struct obj o;
	CHECK(klog_read(&r, b, sizeof b, KLOG_JSON) > 0 && !parse_line(b, &o));
	CHECK(!strcmp(get(&o, "lvl")->str, "panic") && !strcmp(get(&o, "sub")->str, "panic"));
	CHECK(!strcmp(get(&o, "msg")->str, "oops \"quoted\\\" code=7"));
	/* panic with a short ring: tail is everything */
	klog_set_store_level(KLOG_DEBUG); klog_set_console_level(KLOG_DEBUG);
}

static void test_formatter(void)
{
	char b[128];
	int n;
	n = ax_snprintk(b, sizeof b, "%d|%d|%u|%llu|%x", INT_MIN, INT_MAX, UINT_MAX, ULLONG_MAX, 0u);
	CHECK(!strcmp(b, "-2147483648|2147483647|4294967295|18446744073709551615|0") && n == (int)strlen(b));
	n = ax_snprintk(b, sizeof b, "%lld %ld", (long long)LLONG_MIN, (long)LONG_MIN);
	CHECK(!strcmp(b, "-9223372036854775808 -9223372036854775808") && n == (int)strlen(b));
	const char *volatile np = NULL;
	n = ax_snprintk(b, sizeof b, "[%s][%s]", np, "");
	CHECK(!strcmp(b, "[(null)][]") && n == (int)strlen(b));
	n = ax_snprintk(b, sizeof b, "%5d|%05d|%3d|%3s", 42, 42, 7, "ab");
	CHECK(!strncmp(b, "   42|00042|", 12));                    /* width and zero pad (superset) */
	/* truncation contract: returns the length the FULL output needs, always NUL terminated */
	for (usize sz = 1; sz < 12; sz++) {
		memset(b, 'x', sizeof b);
		n = ax_snprintk(b, sz, "%s", "hello world");
		CHECK(n == 11 && strlen(b) == sz - 1 && !memcmp(b, "hello world", sz - 1));
		CHECK(b[sz] == 'x' || sz >= sizeof b);                 /* nothing written past n */
	}
	memset(b, 'x', 8);
	n = ax_snprintk(b, 0, "abc");                               /* n == 0: no write at all */
	CHECK(n == 3 && b[0] == 'x');
	n = ax_snprintk(b, sizeof b, "100%%");
	CHECK(!strcmp(b, "100%"));
	n = ax_snprintk(b, sizeof b, "%c%c", 'o', 'k');
	CHECK(!strcmp(b, "ok") && n == 2);
}

/* Hostile and random input: whatever goes in, every record read back is strict JSON. */
static void test_hostile_messages(void)
{
	unsigned seed = 12345;
	u64 c = klog_next_seq(), last = 0;
	int wrote = 0;
	for (int i = 0; i < 300; i++) {
		char msg[200], sub[24];
		int len = (int)(seed = seed * 1103515245u + 12345u) % 190; if (len < 0) len = -len;
		for (int j = 0; j < len; j++) { seed = seed * 1103515245u + 12345u; msg[j] = (char)((seed >> 16) & 0xff); if (!msg[j]) msg[j] = 1; }
		msg[len] = 0;
		int sl = (int)((seed >> 8) % 20);
		for (int j = 0; j < sl; j++) { seed = seed * 1103515245u + 12345u; sub[j] = (char)((seed >> 16) & 0xff); if (!sub[j]) sub[j] = 'x'; }
		sub[sl] = 0;
		klog_write(i % 4, sub, "%s", msg);     /* msg passed as an ARGUMENT, never as the format */
		wrote++;
	}
	c = klog_next_seq() - 256 < c ? c : klog_next_seq() - 256;
	int n = drain_json(&c, 1, &last);
	CHECK(n > 0 && n <= 256 && n >= 256 - 0 ? n == 256 : n == wrote);
	/* worst-case: a 255-char message made only of control bytes (6x expansion) still fits the reader */
	char ctl[256]; memset(ctl, 1, 255); ctl[255] = 0;
	c = klog_next_seq();
	klog_write(KLOG_INFO, "ctl", "%s", ctl);
	char b[1024]; struct obj o;
	CHECK(klog_read(&c, b, sizeof b, KLOG_JSON) > 0 && !parse_line(b, &o));
	CHECK(get(&o, "trunc") != NULL);
}

int main(void)
{
	cur = serial_sink;
	klog_init();
	klog_set_clock(fake_clock);
	test_cursor();
	test_slow_reader_and_wrap();
	test_levels();
	test_tee_dedup();
	test_reentrancy();
	test_panic();
	test_formatter();
	test_hostile_messages();
	printf("klog glue_ext host tests (NOT run in QEMU): %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
