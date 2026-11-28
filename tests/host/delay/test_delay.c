/* SPDX-License-Identifier: MIT */
/* Host test for kernel/core/delay.c (L11-W06) with a fake ax_clock_us().
 * Frozen API: ax_udelay, ax_mdelay, ax_poll_until_us. Host-tested only. */
#include <stdio.h>
#include "../nocore.h"
#include <stdint.h>
#include <stdbool.h>
#include <signal.h>
#include <unistd.h>
#include <ax/delay.h>

static uint64_t now, step, calls;
uint64_t ax_clock_us(void) { uint64_t v = now; now += step; calls++; return v; }

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

/* Fake ax_delay_us() (ax/time.h, L04): advances the fake clock when it is running (step > 0),
 * does nothing when the clock is stuck. Counts calls so tests can see the stuck-clock fallback. */
static uint64_t delay_us_calls, delay_us_sum;
void ax_delay_us(uint64_t us) { delay_us_calls++; delay_us_sum += us; if (step) now += us; }

struct cnt { unsigned polls, succeed_at; };
static bool cond_after(void *a) { struct cnt *c = a; return ++c->polls >= c->succeed_at; }
static bool never(void *a) { (void)a; return false; }

static void reset(uint64_t start, uint64_t st) { now = start; step = st; calls = 0; delay_us_calls = 0; delay_us_sum = 0; }

/* A hang is a failure, not a stuck test run. */
static void on_alarm(int sig) { (void)sig; (void)!write(1, "FAIL delay: hang (stuck clock)\n", 31); _exit(1); }

int main(void)
{
	ax_test_nocore();
	signal(SIGALRM, on_alarm);
	uint64_t t0;
	struct cnt c;

	/* udelay waits at least the requested time. */
	reset(1000, 1); t0 = now; ax_udelay(50);
	CHECK(now - t0 >= 50);
	/* udelay(0) returns promptly. */
	reset(1000, 1); ax_udelay(0); CHECK(calls <= 3);
	/* mdelay(n) == n*1000 us at least; no 32-bit overflow for large n. */
	reset(5, 1); t0 = now; ax_mdelay(3); CHECK(now - t0 >= 3000);
	reset(5, 1000); t0 = now; ax_mdelay(100000); CHECK(now - t0 >= 100000ull * 1000);
	/* udelay with the maximum argument must not wrap its deadline. */
	reset(0, 1u << 20); t0 = now; ax_udelay(UINT32_MAX); CHECK(now - t0 >= UINT32_MAX);

	/* Wraparound of the 64-bit clock: delay must still complete after the clock wraps. */
	reset(UINT64_MAX - 20, 1); t0 = now; ax_udelay(100);
	CHECK((now - t0) >= 100);              /* unsigned difference is wrap-safe */
	CHECK(calls < 1000);                   /* did not return instantly nor spin forever */
	reset(UINT64_MAX - 20, 1); ax_mdelay(1); CHECK(delay_us_sum == 1000);   /* mdelay(1) = 1000 us via ax_delay_us, across the wrap */

	/* Running clock: the stuck-clock fallback must not be used. */
	reset(100, 10); CHECK(!ax_poll_until_us(never, 0, 500)); CHECK(delay_us_calls == 0);

	/* wait_until: condition already true -> true on first poll, no waiting. */
	c = (struct cnt){0, 1}; reset(0, 1);
	CHECK(ax_poll_until_us(cond_after, &c, 1000)); CHECK(c.polls == 1);
	/* Condition true after a few polls, within timeout. */
	c = (struct cnt){0, 5}; reset(0, 10);
	CHECK(ax_poll_until_us(cond_after, &c, 1000)); CHECK(c.polls == 5);
	/* Timeout: never true -> false, and it did stop. */
	reset(0, 10); CHECK(!ax_poll_until_us(never, 0, 500)); CHECK(now >= 500 && now < 500 + 1000);
	/* Timeout 0: one poll allowed, returns the condition's value, never hangs. */
	c = (struct cnt){0, 1}; reset(0, 1);
	CHECK(ax_poll_until_us(cond_after, &c, 0));
	reset(0, 1); CHECK(!ax_poll_until_us(never, 0, 0));
	/* Condition met on the last possible poll is still success (no timeout/success race). */
	c = (struct cnt){0, 3}; reset(0, 100);
	CHECK(ax_poll_until_us(cond_after, &c, 1000));
	/* Wraparound with timeout: success and timeout both work across the clock wrap. */
	c = (struct cnt){0, 4}; reset(UINT64_MAX - 15, 10);
	CHECK(ax_poll_until_us(cond_after, &c, 1000)); CHECK(c.polls == 4);
	reset(UINT64_MAX - 15, 10); CHECK(!ax_poll_until_us(never, 0, 500));
	/* Max timeout must not overflow the deadline. */
	c = (struct cnt){0, 3}; reset(UINT64_MAX - 5, 7);
	CHECK(ax_poll_until_us(cond_after, &c, UINT32_MAX)); CHECK(c.polls == 3);
	/* Large timeout starting from a high clock value still times out (no early false, no hang). */
	reset(0, 1u << 28); CHECK(!ax_poll_until_us(never, 0, 1000000)); CHECK(calls < 100);
	/* NULL arg is passed through untouched. */
	reset(0, 1); CHECK(!ax_poll_until_us(never, 0, 5));

	/* Stuck clock (ax_clock_us always 0, never advances): wait_until must still time out and
	 * must still see a condition that becomes true. 5 s watchdog turns a hang into a FAIL. */
	alarm(5);
	reset(0, 0); CHECK(!ax_poll_until_us(never, 0, 1000)); CHECK(delay_us_calls > 0);  /* fallback used */
	reset(0, 0); CHECK(!ax_poll_until_us(never, 0, 0));
	reset(0, 0); t0 = now; ax_udelay(50); CHECK(now == 0);            /* returns; stuck clock stays stuck */
	reset(0, 0); ax_mdelay(2);                                         /* returns, no hang */
	c = (struct cnt){0, 4}; reset(0, 0);
	CHECK(ax_poll_until_us(cond_after, &c, 1000)); CHECK(c.polls == 4);
	alarm(0);

	if (fails) { printf("delay: %d of %d checks failed\n", fails, checks); return 1; }
	printf("delay: all passed (%d checks)\n", checks);
	return 0;
}
