/* SPDX-License-Identifier: MIT */
/* RNG_LOCK/RNG_UNLOCK hook test (host-tested). random.c is built with lock_hook.h. */
#include "nodump.h"
#include <ax/random.h>
#include <stdio.h>

int t_locks, t_unlocks, t_depth, t_maxdepth, t_badflags;
static int fails;
#define CHECK(c) do { if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

/* Run one call, require it locked at least once, balanced, and passed flags through. */
#define CALL(expr) do { int l0 = t_locks; expr; \
	CHECK(t_locks > l0); CHECK(t_locks == t_unlocks); CHECK(t_depth == 0); } while (0)

/* Balance-only: these paths touch no shared state (rng_init is early boot, NULL args return early). */
#define CALLQ(expr) do { expr; CHECK(t_locks == t_unlocks); CHECK(t_depth == 0); } while (0)

int main(void)
{
	uint8_t e[32] = {1}, b[16];

	CALLQ(rng_init());
	CALL(rng_add_entropy(e, sizeof e, 100));
	CALL(CHECK(rng_get_bytes(b, sizeof b) < 0));   /* error path must unlock too */
	CALL(rng_add_entropy(e, sizeof e, 156));
	CALL(CHECK(rng_get_bytes(b, sizeof b) == 0));
	CALLQ(CHECK(rng_get_bytes(NULL, 4) == -2));     /* early-return path */
	CALL(rng_add_entropy(e, sizeof e, 256));       /* triggers reseed path */
	CALL(CHECK(rng_get_bytes(b, sizeof b) == 0));
	CHECK(t_maxdepth == 1);                        /* never nested */
	CHECK(t_badflags == 0);
	printf("random lock-hook test: %s (%d lock/unlock pairs)\n", fails ? "FAILED" : "ok", t_locks);
	return fails ? 1 : 0;
}
