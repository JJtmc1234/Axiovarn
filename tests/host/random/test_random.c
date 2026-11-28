/* SPDX-License-Identifier: MIT */
/*
 * Host tests for the kernel CSPRNG core (T020). Evidence level: host-tested.
 * Built against kernel/core/random.c with the host compiler; nothing runs in QEMU.
 * Failures are counted and reported, the program exits 1; it never aborts.
 */
#include "nodump.h"
#include <ax/random.h>
#include <stdio.h>
#include <string.h>

static int fails, checks;

#define CHECK(c) do { checks++; if (!(c)) { fails++; \
	printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void hex(const uint8_t *p, size_t n, char *out)
{
	for (size_t i = 0; i < n; i++)
		sprintf(out + 2 * i, "%02x", p[i]);
}

static int eq_hex(const uint8_t *got, size_t n, const char *want)
{
	char buf[256];
	hex(got, n, buf);
	if (strcmp(buf, want) != 0) {
		printf("  got  %s\n  want %s\n", buf, want);
		return 0;
	}
	return 1;
}

/* ---- ChaCha20 known answers (RFC 8439) ---- */
static void test_chacha20_kat(void)
{
	uint8_t key[32], nonce[12], out[64];
	int i;

	/* 2.3.2 block function test vector */
	for (i = 0; i < 32; i++) key[i] = (uint8_t)i;
	memset(nonce, 0, sizeof nonce);
	nonce[3] = 0x09; nonce[7] = 0x4a;
	rng_chacha20_block(key, 1, nonce, out);
	CHECK(eq_hex(out, 64,
		"10f1e7e4d13b5915500fdd1fa32071c4c7d1f4c733c068030422aa9ac3d46c4e"
		"d2826446079faa0914c2d705d98b02a2b5129cd1de164eb9cbd083e8a2503c4e"));

	/* A.1 test vector #1: zero key, zero nonce, counter 0 */
	memset(key, 0, sizeof key);
	memset(nonce, 0, sizeof nonce);
	rng_chacha20_block(key, 0, nonce, out);
	CHECK(eq_hex(out, 64,
		"76b8e0ada0f13d90405d6ae55386bd28bdd219b8a08ded1aa836efcc8b770dc7"
		"da41597c5157488d7724e03fb8d84a376a43b8f41518a11cc387b669b2ee6586"));

	/* A.1 test vector #2: zero key, nonce 0..0 and counter 1 */
	rng_chacha20_block(key, 1, nonce, out);
	CHECK(eq_hex(out, 64,
		"9f07e7be5551387a98ba977c732d080dcb0f29a048e3656912c6533e32ee7aed"
		"29b721769ce64e43d57133b074d839d531ed1f28510afb45ace10a1f4b794d6f"));

	/* output buffer fully written, input key untouched */
	memset(key, 0x42, sizeof key);
	{
		uint8_t k2[32];
		memcpy(k2, key, 32);
		memset(out, 0xEE, sizeof out);
		rng_chacha20_block(key, 7, nonce, out);
		CHECK(memcmp(k2, key, 32) == 0);
		CHECK(memcmp(out, "\xEE\xEE\xEE\xEE\xEE\xEE\xEE\xEE", 8) != 0);
	}
}

/* ---- BLAKE2s-256 known answers (RFC 7693 "abc"; others from Python hashlib) ---- */
static void test_blake2s_kat(void)
{
	static const struct { size_t n; const char *h; } v[] = {
		{0,   "69217a3079908094e11121d042354a7c1f55b6482ca1a51e1b250dfd1ed0eef9"},
		{1,   "e34d74dbaf4ff4c6abd871cc220451d2ea2648846c7757fbaac82fe51ad64bea"},
		{3,   "e8f91c6ef232a041452ab0e149070cdd7dd1769e75b3a5921be37876c45c9900"},
		{63,  "e57cb79487dd57902432b250733813bd96a84efce59f650fac26e6696aefafc3"},
		{64,  "56f34e8b96557e90c1f24b52d0c89d51086acf1b00f634cf1dde9233b8eaaa3e"},
		{65,  "1b53ee94aaf34e4b159d48de352c7f0661d0a40edff95a0b1639b4090e974472"},
		{127, "f18417b39d617ab1c18fdf91ebd0fc6d5516bb34cf39364037bce81fa04cecb1"},
		{128, "1fa877de67259d19863a2a34bcc6962a2b25fcbf5cbecd7ede8f1fa36688a796"},
		{129, "5bd169e67c82c2c2e98ef7008bdf261f2ddf30b1c00f9e7f275bb3e8a28dc9a2"},
		{200, "6d244e1a06ce4ef578dd0f63aff0936706735119ca9c8d22d86c801414ab9741"},
	};
	uint8_t msg[200], out[32];
	size_t i;

	rng_blake2s("abc", 3, out);
	CHECK(eq_hex(out, 32,
		"508c5e8c327c14e2e1a72ba34eeb452f37458b209ed63a294d999b4c86675982"));
	rng_blake2s(NULL, 0, out);
	CHECK(eq_hex(out, 32, v[0].h));
	for (i = 0; i < sizeof msg; i++) msg[i] = (uint8_t)i;
	for (i = 0; i < sizeof v / sizeof v[0]; i++) {
		rng_blake2s(msg, v[i].n, out);
		if (!eq_hex(out, 32, v[i].h))
			printf("  (length %zu)\n", v[i].n);
		CHECK(eq_hex(out, 32, v[i].h));
	}
}

/* ---- helpers ---- */
static void seed_full(uint8_t tag)
{
	uint8_t e[32];
	memset(e, tag, sizeof e);
	rng_add_entropy(e, sizeof e, 256);
}

/* ---- state machine and "no output before seeded" ---- */
static void test_state_machine(void)
{
	uint8_t buf[32], e[64];
	int i;

	rng_init();
	CHECK(rng_seed_state() == 0);
	CHECK(rng_hw_source_mask() == 0);

	memset(buf, 0xA5, sizeof buf);
	CHECK(rng_get_bytes(buf, sizeof buf) < 0);
	for (i = 0; i < 32; i++) if (buf[i] != 0xA5) break;
	CHECK(i == 32); /* nothing written while unseeded */

	/* bytes with zero credit do not change the state */
	memset(e, 0x11, sizeof e);
	rng_add_entropy(e, sizeof e, 0);
	CHECK(rng_seed_state() == 0);
	CHECK(rng_get_bytes(buf, sizeof buf) < 0);

	/* 1 bit: weak, still no output */
	rng_add_entropy(e, 1, 1);
	CHECK(rng_seed_state() == 1);
	memset(buf, 0xA5, sizeof buf);
	CHECK(rng_get_bytes(buf, sizeof buf) < 0);
	for (i = 0; i < 32; i++) if (buf[i] != 0xA5) break;
	CHECK(i == 32);

	/* up to 255 credited bits is still weak */
	rng_add_entropy(e, 31, 248);   /* total 249 */
	rng_add_entropy(e, 1, 6);      /* total 255 */
	CHECK(rng_seed_state() == 1);
	CHECK(rng_get_bytes(buf, sizeof buf) < 0);

	/* 256th bit crosses into seeded */
	rng_add_entropy(e, 1, 1);
	CHECK(rng_seed_state() == 2);
	CHECK(rng_get_bytes(buf, sizeof buf) == 0);

	/* state stays seeded as more entropy arrives */
	rng_add_entropy(e, 8, 64);
	CHECK(rng_seed_state() == 2);

	/* rng_init wipes everything back to unseeded, including the hw mask */
	rng_set_hw_source_mask(0x5);
	CHECK(rng_hw_source_mask() == 0x5);
	rng_init();
	CHECK(rng_seed_state() == 0);
	CHECK(rng_hw_source_mask() == 0);
	CHECK(rng_get_bytes(buf, sizeof buf) < 0);
}

static void test_credit_cap_and_args(void)
{
	uint8_t e[64], buf[16];

	memset(e, 0x77, sizeof e);

	/* credit is capped at 8 bits per byte: 4 bytes claiming 1000 bits is 32 */
	rng_init();
	rng_add_entropy(e, 4, 1000);
	CHECK(rng_seed_state() == 1);
	CHECK(rng_get_bytes(buf, sizeof buf) < 0);

	/* 32 bytes may legitimately earn 256 bits */
	rng_init();
	rng_add_entropy(e, 32, 100000);
	CHECK(rng_seed_state() == 2);

	/* NULL input with n > 0 is ignored, gives no credit, does not crash */
	rng_init();
	rng_add_entropy(NULL, 64, 512);
	CHECK(rng_seed_state() == 0);

	/* NULL output buffer: n > 0 is an error, n == 0 is fine; seeded only */
	CHECK(rng_get_bytes(NULL, 4) < 0);
	seed_full(1);
	CHECK(rng_get_bytes(NULL, 4) == -2);
	CHECK(rng_get_bytes(NULL, 0) == 0);
	CHECK(rng_get_bytes(buf, 0) == 0);

	/* many calls of zero credit never seed */
	rng_init();
	for (int i = 0; i < 1000; i++)
		rng_add_entropy(e, sizeof e, 0);
	CHECK(rng_seed_state() == 0);
}

/* ---- output behaviour ---- */
static void gen(uint8_t tag, uint8_t *out, size_t n)
{
	rng_init();
	seed_full(tag);
	CHECK(rng_get_bytes(out, n) == 0);
}

static void test_output(void)
{
	uint8_t a[64], b[64], c[64], big[65536];
	size_t ones = 0, i;
	int j;

	/* deterministic given identical input */
	gen(9, a, 64);
	gen(9, b, 64);
	CHECK(memcmp(a, b, 64) == 0);

	/* different seed input gives different output */
	gen(10, c, 64);
	CHECK(memcmp(a, c, 64) != 0);

	/* successive calls differ (fast key erasure moves the key every call) */
	rng_init(); seed_full(9);
	CHECK(rng_get_bytes(a, 64) == 0);
	CHECK(rng_get_bytes(b, 64) == 0);
	CHECK(rng_get_bytes(c, 64) == 0);
	CHECK(memcmp(a, b, 64) != 0);
	CHECK(memcmp(b, c, 64) != 0);
	CHECK(memcmp(a, c, 64) != 0);

	/* odd lengths work and are not all zero */
	rng_init(); seed_full(3);
	for (j = 1; j <= 130; j += 7) {
		uint8_t t[130], z = 0;
		memset(t, 0, sizeof t);
		CHECK(rng_get_bytes(t, (size_t)j) == 0);
		for (int k = 0; k < j; k++) z |= t[k];
		CHECK(z != 0);
		for (int k = j; k < 130; k++) CHECK(t[k] == 0); /* no overrun */
	}

	/* coarse bias check on 64 KiB with a fixed seed: ones ratio near 50% */
	rng_init(); seed_full(0x5a);
	CHECK(rng_get_bytes(big, sizeof big) == 0);
	for (i = 0; i < sizeof big; i++)
		for (j = 0; j < 8; j++)
			ones += (big[i] >> j) & 1;
	CHECK(ones > sizeof big * 8 * 49 / 100 && ones < sizeof big * 8 * 51 / 100);
	{ /* every byte value occurs */
		unsigned cnt[256] = {0}; int missing = 0;
		for (i = 0; i < sizeof big; i++) cnt[big[i]]++;
		for (j = 0; j < 256; j++) if (!cnt[j]) missing++;
		CHECK(missing == 0);
	}
}

/* ---- reseeding ---- */
static void test_reseed(void)
{
	uint8_t base[48], r1[48], r2[48], r3[48], e[64];

	memset(e, 0xC3, sizeof e);

	gen(9, base, sizeof base);

	/* less than RNG_RESEED_BITS of fresh credit: key unchanged, same output */
	rng_init(); seed_full(9);
	rng_add_entropy(e, 32, RNG_RESEED_BITS - 1);
	CHECK(rng_get_bytes(r1, sizeof r1) == 0);
	CHECK(memcmp(base, r1, sizeof base) == 0);

	/* the missing bit tips it over: the next request reseeds */
	rng_init(); seed_full(9);
	rng_add_entropy(e, 32, RNG_RESEED_BITS - 1);
	rng_add_entropy(e, 1, 1);
	CHECK(rng_get_bytes(r2, sizeof r2) == 0);
	CHECK(memcmp(base, r2, sizeof base) != 0);

	/* uncredited bytes never reseed, however much is added */
	rng_init(); seed_full(9);
	for (int i = 0; i < 50; i++) rng_add_entropy(e, sizeof e, 0);
	CHECK(rng_get_bytes(r3, sizeof r3) == 0);
	CHECK(memcmp(base, r3, sizeof base) == 0);

	/* reseed depends on the data added, not just the credit */
	{
		uint8_t f[32], q1[48], q2[48];
		memset(f, 0x3C, sizeof f);
		rng_init(); seed_full(9);
		rng_add_entropy(e, 32, 256);
		CHECK(rng_get_bytes(q1, sizeof q1) == 0);
		rng_init(); seed_full(9);
		rng_add_entropy(f, 32, 256);
		CHECK(rng_get_bytes(q2, sizeof q2) == 0);
		CHECK(memcmp(q1, q2, sizeof q1) != 0);
	}

	/* reseed is repeatable: pending resets, a second 256 bits reseeds again */
	{
		uint8_t s1[32], s2[32], s3[32];
		rng_init(); seed_full(9);
		rng_add_entropy(e, 32, 256);
		CHECK(rng_get_bytes(s1, sizeof s1) == 0);
		rng_add_entropy(e, 32, 256);
		CHECK(rng_get_bytes(s2, sizeof s2) == 0);
		CHECK(rng_get_bytes(s3, sizeof s3) == 0);
		CHECK(memcmp(s1, s2, 32) != 0 && memcmp(s2, s3, 32) != 0);
	}
}

/* ---- fallback path, simulated sources at the core interface ----
 * This simulates what the boot seeding does when strong hardware sources fail
 * (RDSEED/RDRAND absent) and only jitter samples at ~1 credited bit each are
 * available. It exercises the core's behaviour, not entropy_hw.c or random_boot.c.
 */
static uint64_t lcg_state;
static uint8_t sim_sample(void)
{
	lcg_state = lcg_state * 6364136223846793005ull + 1442695040888963407ull;
	return (uint8_t)(lcg_state >> 56);
}

static void test_fallback(void)
{
	uint8_t buf[16], s;
	int n, seeded_at = -1;

	/* all hardware sources failed: mask zero, state unseeded, no output */
	rng_init();
	rng_set_hw_source_mask(0);
	CHECK(rng_hw_source_mask() == 0);
	CHECK(rng_seed_state() == 0);
	CHECK(rng_get_bytes(buf, sizeof buf) < 0);

	/* jitter fallback: one sample, 1 credited bit each */
	lcg_state = 1;
	for (n = 1; n <= 400; n++) {
		s = sim_sample();
		rng_add_entropy(&s, 1, 1);
		if (seeded_at < 0 && rng_seed_state() == 2) seeded_at = n;
		if (n < 256) {
			CHECK(rng_seed_state() == 1);
			CHECK(rng_get_bytes(buf, sizeof buf) < 0);
		}
	}
	CHECK(seeded_at == 256);
	CHECK(rng_get_bytes(buf, sizeof buf) == 0);

	/* a lying source claims 8 bits for a byte of constant data: cap is 8/byte,
	 * the core cannot detect lies, so 32 such bytes seed it. Document, not fix. */
	rng_init();
	{
		uint8_t z[32] = {0};
		rng_add_entropy(z, sizeof z, 256);
		CHECK(rng_seed_state() == 2);
	}

	/* partial hardware success: mask records it, weak credit alone is not enough */
	rng_init();
	rng_set_hw_source_mask(0x2);
	{
		uint8_t h[8] = {1, 2, 3, 4, 5, 6, 7, 8};
		rng_add_entropy(h, sizeof h, 32);
	}
	CHECK(rng_hw_source_mask() == 0x2);
	CHECK(rng_seed_state() == 1);
	CHECK(rng_get_bytes(buf, sizeof buf) < 0);
	{ /* then a strong source tops it up */
		uint8_t h[32] = {9};
		rng_add_entropy(h, sizeof h, 224);
	}
	CHECK(rng_seed_state() == 2);
	CHECK(rng_get_bytes(buf, sizeof buf) == 0);
}

int main(void)
{
	test_chacha20_kat();
	test_blake2s_kat();
	test_state_machine();
	test_credit_cap_and_args();
	test_output();
	test_reseed();
	test_fallback();
	printf("random host tests: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
