/* SPDX-License-Identifier: MIT */
/* Host test for kernel/log/klog.c and klog_fmt.c. HOST ONLY, not run in QEMU. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ax/klog.h>
#include <ax/printk.h>
#include "nodump.h"

static ax_log_sink_t cur;
static char serial[8192];
static unsigned slen;
static void serial_sink(char c) { if (slen < sizeof serial - 1) serial[slen++] = c; serial[slen] = 0; }
void ax_log_set_sink(ax_log_sink_t s) { cur = s ? s : serial_sink; }
ax_log_sink_t ax_log_get_sink(void) { return cur; }

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static u64 fake_clock(void) { return 5000000123ull; }

static void say(const char *s) { while (*s) cur(*s++); }

int main(void)
{
	char b[256];
	u64 cur_seq = 1;
	int n;

	cur = serial_sink;
	CHECK(!klog_ready());
	klog_init();
	CHECK(klog_ready());
	CHECK(cur != serial_sink);                       /* tee installed */

	/* formatter */
	n = ax_snprintk(b, sizeof b, "%s %d %u %x %lu %llx %zu %c %% %p", "a", -5, 7u, 255u,
			12ul, 0xabcdull, (size_t)9, 'z', (void *)0x10);
	CHECK(!strcmp(b, "a -5 7 ff 12 abcd 9 z % 0x0000000000000010"));
	CHECK(n == (int)strlen(b));
	n = ax_snprintk(b, 4, "hello");
	CHECK(n == 5 && !strcmp(b, "hel"));

	/* raw printk goes to serial unchanged and into the ring as printk/info */
	say("raw line\n");
	CHECK(strstr(serial, "raw line\n"));
	n = klog_read(&cur_seq, b, sizeof b, KLOG_JSON);
	CHECK(n > 0 && strstr(b, "\"sub\":\"printk\"") && strstr(b, "\"msg\":\"raw line\""));
	CHECK(strncmp(b, "{\"v\":1", 6) == 0);
	CHECK(cur_seq == 2);

	/* ax_log style write: console text [ERR] msg, one ring record, no tee duplicate */
	slen = 0; serial[0] = 0;
	klog_write(KLOG_ERR, "boot", "bad %d", 42);
	CHECK(!strcmp(serial, "[ERR] bad 42\n"));
	n = klog_read(&cur_seq, b, sizeof b, KLOG_JSON);
	CHECK(n > 0 && strstr(b, "\"lvl\":\"err\"") && strstr(b, "\"sub\":\"boot\"") && strstr(b, "bad 42"));
	CHECK(klog_read(&cur_seq, b, sizeof b, KLOG_JSON) == 0);   /* no tee double record */
	CHECK(klog_next_seq() == 3);

	/* console level hides echo but still stores */
	klog_set_console_level(KLOG_WARN);
	slen = 0; serial[0] = 0;
	klog_write(KLOG_INFO, "boot", "quiet");
	CHECK(slen == 0);
	n = klog_read(&cur_seq, b, sizeof b, KLOG_JSON);
	CHECK(n > 0 && strstr(b, "quiet"));
	klog_set_console_level(KLOG_DEBUG);

	/* store level */
	klog_set_store_level(KLOG_WARN);
	klog_write(KLOG_DEBUG, "x", "nostore");
	CHECK(klog_next_seq() == 4);
	klog_set_store_level(KLOG_DEBUG);

	/* clock and text format */
	klog_set_clock(fake_clock);
	klog_write(KLOG_WARN, "t", "timed");
	n = klog_read(&cur_seq, b, sizeof b, KLOG_TEXT);
	CHECK(n > 0 && !strcmp(b, "[    5.000000] warn timed\n"));
	cur_seq = 4;
	n = klog_read(&cur_seq, b, sizeof b, KLOG_JSON);
	CHECK(strstr(b, "\"ts\":5000000123"));

	/* too small buffer keeps the cursor */
	cur_seq = 1;
	CHECK(klog_read(&cur_seq, b, 10, KLOG_JSON) == -1 && cur_seq == 1);

	/* wrap: cursor older than oldest jumps forward, dropped counts */
	for (int i = 0; i < 1000; i++)
		klog_write(KLOG_INFO, "w", "n%d", i);
	CHECK(klog_dropped() > 0);
	cur_seq = 1;
	n = klog_read(&cur_seq, b, sizeof b, KLOG_JSON);
	CHECK(n > 0 && cur_seq == klog_first_seq() + 1);

	/* long message: trunc flag */
	{
		char big[400];
		memset(big, 'a', sizeof big - 1); big[sizeof big - 1] = 0;
		klog_write(KLOG_INFO, "w", "%s", big);
		cur_seq = klog_next_seq() - 1;
		char jb[512];
		n = klog_read(&cur_seq, jb, sizeof jb, KLOG_JSON);
		CHECK(n > 0 && strstr(jb, "\"trunc\":true"));
	}

	/* lock busy: records are dropped, never spin, console echo still happens */
	{
		extern void klog_host_set_lock_busy(int);
		u64 before = klog_next_seq();

		slen = 0; serial[0] = 0;
		klog_host_set_lock_busy(1);
		klog_write(KLOG_ERR, "x", "while busy");
		say("busy printk\n");
		klog_host_set_lock_busy(0);
		CHECK(klog_next_seq() == before);
		CHECK(strstr(serial, "[ERR] while busy\n") && strstr(serial, "busy printk\n"));
		klog_write(KLOG_ERR, "x", "after busy");
		CHECK(klog_next_seq() == before + 1);
	}

	/* panic: records panic level, prints tail, bounded */
	{
		va_list ap;
		extern void kp(const char *, ...);
		slen = 0; serial[0] = 0;
		klog_set_store_level(KLOG_ERR); klog_set_console_level(KLOG_ERR);
		kp("oops %d", 7);
		CHECK(strstr(serial, "klog tail:\n") && strstr(serial, "panic oops 7"));
		(void)ap;
		cur_seq = klog_next_seq() - 1;
		n = klog_read(&cur_seq, b, sizeof b, KLOG_JSON);
		CHECK(n > 0 && strstr(b, "\"lvl\":\"panic\"") && strstr(b, "oops 7"));
	}

	printf(fails ? "klog glue: %d FAILED\n" : "klog glue: all passed (host only)\n", fails);
	return fails != 0;
}

void kp(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	klog_panic(fmt, ap);
	va_end(ap);
}
