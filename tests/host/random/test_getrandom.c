/* SPDX-License-Identifier: MIT */
/* Host tests for ax_rng_getrandom (T020). Evidence: host-tested. Never aborts; exits 1 on failure. */
#include "nodump.h"
#include <ax/random.h>
#include <ax/syscall.h>
#include <stdio.h>
#include <string.h>

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; \
	printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

#define SENT 0xA5
#define BUFN 300

static void seed(void)
{
	uint8_t e[32];
	memset(e, 0x42, sizeof e);
	rng_add_entropy(e, sizeof e, 256);
}

static int all_sentinel(const uint8_t *p, size_t n)
{
	for (size_t i = 0; i < n; i++) if (p[i] != SENT) return 0;
	return 1;
}

/* Count of bytes in [0,n) that differ from the sentinel: output was really written. */
static size_t written(const uint8_t *p, size_t n)
{
	size_t c = 0;
	for (size_t i = 0; i < n; i++) if (p[i] != SENT) c++;
	return c;
}

int main(void)
{
	static const unsigned combos[] = {0, 1, 2, 3, 4, 5, 6, 7, 0xff};
	uint8_t b[BUFN], b2[BUFN];
	size_t k;

	/* ---- unseeded, no INSECURE: -EAGAIN for every flag combo, buffer untouched ---- */
	for (k = 0; k < sizeof combos / sizeof combos[0]; k++) {
		unsigned f = combos[k] & ~(unsigned)AX_RNG_INSECURE;
		rng_init();
		memset(b, SENT, sizeof b);
		CHECK(ax_rng_getrandom(b, 32, f) == -AX_EAGAIN);
		CHECK(all_sentinel(b, sizeof b));
		CHECK(rng_seed_state() == 0);
	}
	/* weak state (1 bit credited) behaves as unseeded */
	rng_init();
	rng_add_entropy("x", 1, 1);
	memset(b, SENT, sizeof b);
	CHECK(rng_seed_state() == 1);
	CHECK(ax_rng_getrandom(b, 16, 0) == -AX_EAGAIN);
	CHECK(ax_rng_getrandom(b, 16, AX_RNG_NONBLOCK) == -AX_EAGAIN);
	CHECK(all_sentinel(b, sizeof b));

	/* ---- unseeded + INSECURE: returns n, fills, state unchanged, calls differ ---- */
	for (unsigned base = 0; base < 4; base++) {   /* with every NONBLOCK/RANDOM combo */
		rng_init();
		memset(b, SENT, sizeof b);
		CHECK(ax_rng_getrandom(b, 64, base | AX_RNG_INSECURE) == 64);
		CHECK(written(b, 64) > 50);               /* real output (chance of a SENT byte is tiny) */
		CHECK(all_sentinel(b + 64, sizeof b - 64)); /* nothing past n */
		CHECK(rng_seed_state() == 0);             /* state unchanged */
		CHECK(ax_rng_getrandom(b2, 64, base | AX_RNG_INSECURE) == 64);
		CHECK(memcmp(b, b2, 64) != 0);            /* successive calls differ */
		CHECK(rng_seed_state() == 0);
		/* still unseeded for the secure path afterwards */
		CHECK(ax_rng_getrandom(b2, 8, base) == -AX_EAGAIN);
	}
	/* INSECURE does not credit entropy: state stays weak at weak */
	rng_init();
	rng_add_entropy("x", 1, 1);
	CHECK(ax_rng_getrandom(b, 32, AX_RNG_INSECURE) == 32);
	CHECK(rng_seed_state() == 1);
	/* deterministic after rng_init apart from the counter */
	{
		uint8_t r1[64], r2[64];
		rng_init(); CHECK(ax_rng_getrandom(r1, 64, AX_RNG_INSECURE) == 64);
		rng_init(); CHECK(ax_rng_getrandom(r2, 64, AX_RNG_INSECURE) == 64);
		CHECK(memcmp(r1, r2, 64) == 0);
	}

	/* ---- seeded: returns n, fills, all flag combos incl. RANDOM ignored ---- */
	for (k = 0; k < sizeof combos / sizeof combos[0]; k++) {
		rng_init(); seed();
		memset(b, SENT, sizeof b);
		CHECK(ax_rng_getrandom(b, 100, combos[k]) == 100);
		CHECK(written(b, 100) > 85);
		CHECK(all_sentinel(b + 100, sizeof b - 100));
		CHECK(rng_seed_state() == 2);
	}
	/* RANDOM is ignored: same seed + same call history gives identical bytes */
	{
		uint8_t r0[64], r1[64];
		rng_init(); seed(); CHECK(ax_rng_getrandom(r0, 64, 0) == 64);
		rng_init(); seed(); CHECK(ax_rng_getrandom(r1, 64, AX_RNG_RANDOM) == 64);
		CHECK(memcmp(r0, r1, 64) == 0);
	}
	/* seeded: successive calls differ */
	rng_init(); seed();
	CHECK(ax_rng_getrandom(b, 64, 0) == 64);
	CHECK(ax_rng_getrandom(b2, 64, 0) == 64);
	CHECK(memcmp(b, b2, 64) != 0);

	/* ---- size and argument limits ---- */
	for (int s = 0; s < 2; s++) {
		for (k = 0; k < sizeof combos / sizeof combos[0]; k++) {
			unsigned f = combos[k];
			rng_init(); if (s) seed();
			/* n = 256 ok when it can be served */
			memset(b, SENT, sizeof b);
			if (s || (f & AX_RNG_INSECURE)) {
				CHECK(ax_rng_getrandom(b, 256, f) == 256);
				CHECK(written(b, 256) > 220);
				CHECK(all_sentinel(b + 256, sizeof b - 256));
			} else {
				CHECK(ax_rng_getrandom(b, 256, f) == -AX_EAGAIN);
				CHECK(all_sentinel(b, sizeof b));
			}
			/* n = 257: -EINVAL in every state and flag combo, buffer untouched */
			memset(b, SENT, sizeof b);
			CHECK(ax_rng_getrandom(b, 257, f) == -AX_EINVAL);
			CHECK(ax_rng_getrandom(b, (size_t)-1, f) == -AX_EINVAL);
			CHECK(all_sentinel(b, sizeof b));
			/* NULL with n > 0: -EINVAL; n == 0: 0, with or without a buffer */
			CHECK(ax_rng_getrandom(NULL, 8, f) == -AX_EINVAL);
			CHECK(ax_rng_getrandom(NULL, 0, f) == 0);
			CHECK(ax_rng_getrandom(b, 0, f) == 0);
			CHECK(all_sentinel(b, sizeof b));
		}
	}

	/* ---- n = 1..256 boundary: exactly n bytes touched in seeded state ---- */
	rng_init(); seed();
	for (size_t n = 1; n <= 256; n += 15) {
		memset(b, SENT, sizeof b);
		CHECK(ax_rng_getrandom(b, n, 0) == (long)n);
		CHECK(all_sentinel(b + n, sizeof b - n));
	}

	printf("getrandom host tests: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
