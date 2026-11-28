/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Kernel CSPRNG core (T020, L16-W02).
 *
 * Output: ChaCha20 (RFC 8439) keystream with fast key erasure: after every
 * request (and every RNG_REKEY_BLOCKS blocks) the key is replaced by fresh
 * keystream that is never handed out, so a later state compromise does not
 * reveal earlier output.
 *
 * Pool: 32 byte BLAKE2s-256 chaining value. Every input is absorbed as
 * pool = BLAKE2s(pool || le64(len) || data). Reseed derives the key as
 * BLAKE2s(key || pool || "rng-reseed") and then ratchets the pool. Entropy
 * credit is the caller's claim and is only counted, never verified here.
 *
 * Locking hook: see RNG_LOCK in random.h. Calls must be serialized.
 *
 * Freestanding: no libc, no allocation, no logging (host-testable as is).
 */
#include <ax/random.h>
#include <ax/syscall.h> /* AX_EINVAL, AX_EAGAIN */

#define RNG_REKEY_BLOCKS 0x10000u /* 4 MiB of output per key at most */

static struct {
	uint8_t  key[32];
	uint8_t  pool[32];      /* BLAKE2s chaining value */
	uint64_t credited;      /* total credited bits, saturating */
	uint64_t pending;       /* credited bits since last reseed */
	uint64_t calls;         /* generation counter, used as nonce */
	uint64_t hw_mask;
	unsigned state;
} rng;

static inline uint32_t rotl32(uint32_t v, int c) { return (v << c) | (v >> (32 - c)); }
static inline uint32_t ld32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static inline void st32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void wipe(void *p, size_t n)
{
	volatile uint8_t *v = p;
	while (n--)
		*v++ = 0;
}

#define QR(a, b, c, d)                      \
	a += b; d ^= a; d = rotl32(d, 16);  \
	c += d; b ^= c; b = rotl32(b, 12);  \
	a += b; d ^= a; d = rotl32(d, 8);   \
	c += d; b ^= c; b = rotl32(b, 7)

void rng_chacha20_block(const uint8_t key[32], uint32_t counter,
			const uint8_t nonce[12], uint8_t out[64])
{
	uint32_t in[16], x[16];
	int i;

	in[0] = 0x61707865; in[1] = 0x3320646e; in[2] = 0x79622d32; in[3] = 0x6b206574;
	for (i = 0; i < 8; i++)
		in[4 + i] = ld32(key + 4 * i);
	in[12] = counter;
	for (i = 0; i < 3; i++)
		in[13 + i] = ld32(nonce + 4 * i);
	for (i = 0; i < 16; i++)
		x[i] = in[i];
	for (i = 0; i < 10; i++) {
		QR(x[0], x[4], x[8],  x[12]);
		QR(x[1], x[5], x[9],  x[13]);
		QR(x[2], x[6], x[10], x[14]);
		QR(x[3], x[7], x[11], x[15]);
		QR(x[0], x[5], x[10], x[15]);
		QR(x[1], x[6], x[11], x[12]);
		QR(x[2], x[7], x[8],  x[13]);
		QR(x[3], x[4], x[9],  x[14]);
	}
	for (i = 0; i < 16; i++)
		st32(out + 4 * i, x[i] + in[i]);
	wipe(in, sizeof in);
	wipe(x, sizeof x);
}

/* ---- BLAKE2s-256 (RFC 7693), unkeyed, incremental ---- */
struct b2s { uint32_t h[8]; uint32_t t[2]; uint8_t buf[64]; uint32_t len; };

static const uint32_t b2s_iv[8] = {
	0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A,
	0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19 };
static const uint8_t b2s_sigma[10][16] = {
	{ 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,15},
	{14,10, 4, 8, 9,15,13, 6, 1,12, 0, 2,11, 7, 5, 3},
	{11, 8,12, 0, 5, 2,15,13,10,14, 3, 6, 7, 1, 9, 4},
	{ 7, 9, 3, 1,13,12,11,14, 2, 6, 5,10, 4, 0,15, 8},
	{ 9, 0, 5, 7, 2, 4,10,15,14, 1,11,12, 6, 8, 3,13},
	{ 2,12, 6,10, 0,11, 8, 3, 4,13, 7, 5,15,14, 1, 9},
	{12, 5, 1,15,14,13, 4,10, 0, 7, 6, 3, 9, 2, 8,11},
	{13,11, 7,14,12, 1, 3, 9, 5, 0,15, 4, 8, 6, 2,10},
	{ 6,15,14, 9,11, 3, 0, 8,12, 2,13, 7, 1, 4,10, 5},
	{10, 2, 8, 4, 7, 6, 1, 5,15,11, 9,14, 3,12,13, 0} };

static inline uint32_t rotr32(uint32_t v, int c) { return (v >> c) | (v << (32 - c)); }

#define B2G(a, b, c, d, x, y)                         \
	v[a] = v[a] + v[b] + (x); v[d] = rotr32(v[d] ^ v[a], 16); \
	v[c] = v[c] + v[d];       v[b] = rotr32(v[b] ^ v[c], 12); \
	v[a] = v[a] + v[b] + (y); v[d] = rotr32(v[d] ^ v[a], 8);  \
	v[c] = v[c] + v[d];       v[b] = rotr32(v[b] ^ v[c], 7)

static void b2s_compress(struct b2s *c, int last)
{
	uint32_t v[16], m[16];
	int i, r;

	for (i = 0; i < 16; i++)
		m[i] = ld32(c->buf + 4 * i);
	for (i = 0; i < 8; i++) {
		v[i] = c->h[i];
		v[i + 8] = b2s_iv[i];
	}
	v[12] ^= c->t[0];
	v[13] ^= c->t[1];
	if (last)
		v[14] = ~v[14];
	for (r = 0; r < 10; r++) {
		const uint8_t *s = b2s_sigma[r];
		B2G(0, 4,  8, 12, m[s[0]],  m[s[1]]);
		B2G(1, 5,  9, 13, m[s[2]],  m[s[3]]);
		B2G(2, 6, 10, 14, m[s[4]],  m[s[5]]);
		B2G(3, 7, 11, 15, m[s[6]],  m[s[7]]);
		B2G(0, 5, 10, 15, m[s[8]],  m[s[9]]);
		B2G(1, 6, 11, 12, m[s[10]], m[s[11]]);
		B2G(2, 7,  8, 13, m[s[12]], m[s[13]]);
		B2G(3, 4,  9, 14, m[s[14]], m[s[15]]);
	}
	for (i = 0; i < 8; i++)
		c->h[i] ^= v[i] ^ v[i + 8];
	wipe(v, sizeof v);
	wipe(m, sizeof m);
}

static void b2s_init(struct b2s *c)
{
	int i;

	for (i = 0; i < 8; i++)
		c->h[i] = b2s_iv[i];
	c->h[0] ^= 0x01010020; /* digest 32, key 0, fanout 1, depth 1 */
	c->t[0] = c->t[1] = 0;
	c->len = 0;
	for (i = 0; i < 64; i++)
		c->buf[i] = 0;
}

static void b2s_update(struct b2s *c, const uint8_t *p, size_t n)
{
	while (n) {
		if (c->len == 64) { /* only compress a full block when more data follows */
			c->t[0] += 64;
			if (c->t[0] < 64)
				c->t[1]++;
			b2s_compress(c, 0);
			c->len = 0;
		}
		c->buf[c->len++] = *p++;
		n--;
	}
}

static void b2s_final(struct b2s *c, uint8_t out[32])
{
	uint32_t add = c->len;

	c->t[0] += add;
	if (c->t[0] < add)
		c->t[1]++;
	while (c->len < 64)
		c->buf[c->len++] = 0;
	b2s_compress(c, 1);
	for (int i = 0; i < 8; i++)
		st32(out + 4 * i, c->h[i]);
	wipe(c, sizeof *c);
}

void rng_blake2s(const void *data, size_t n, uint8_t out[32])
{
	struct b2s c;

	b2s_init(&c);
	b2s_update(&c, data, n);
	b2s_final(&c, out);
}

/* pool = BLAKE2s(pool || le64(n) || data) */
static void pool_absorb(const uint8_t *p, size_t n)
{
	struct b2s c;
	uint8_t hdr[8];

	for (int i = 0; i < 8; i++)
		hdr[i] = (uint8_t)((uint64_t)n >> (8 * i));
	b2s_init(&c);
	b2s_update(&c, rng.pool, 32);
	b2s_update(&c, hdr, 8);
	b2s_update(&c, p, n);
	b2s_final(&c, rng.pool);
}

static void update_state(void)
{
	if (rng.credited >= RNG_SEED_BITS)
		rng.state = RNG_SEEDED;
	else if (rng.credited > 0)
		rng.state = RNG_WEAK;
	else
		rng.state = RNG_UNSEEDED;
}

/* key = BLAKE2s(key || pool || "rng-reseed"); then ratchet the pool one way. */
static void reseed(void)
{
	struct b2s c;
	static const uint8_t tag[] = "rng-reseed";
	static const uint8_t tag2[] = "rng-ratch";

	b2s_init(&c);
	b2s_update(&c, rng.key, 32);
	b2s_update(&c, rng.pool, 32);
	b2s_update(&c, tag, sizeof tag - 1);
	b2s_final(&c, rng.key);
	rng.pending = 0;
	b2s_init(&c);
	b2s_update(&c, rng.pool, 32);
	b2s_update(&c, tag2, sizeof tag2 - 1);
	b2s_final(&c, rng.pool);
}

void rng_init(void)
{
	wipe(&rng, sizeof rng);
	rng.state = RNG_UNSEEDED;
}

void rng_set_hw_source_mask(uint64_t mask) { rng.hw_mask = mask; }
uint64_t rng_hw_source_mask(void) { return rng.hw_mask; }
unsigned rng_seed_state(void) { return rng.state; }

void rng_add_entropy(const void *p, size_t n, unsigned bits_credited)
{
	uint64_t max_bits;
	unsigned long fl;

	if (!p && n)
		return;
	/* Never credit more than 8 bits per input byte. */
	max_bits = (uint64_t)n * 8u;
	if (bits_credited > max_bits)
		bits_credited = (unsigned)max_bits;

	RNG_LOCK(fl);
	pool_absorb(p, n); /* length is domain separated inside pool_absorb */

	if (rng.credited + bits_credited < rng.credited)
		rng.credited = UINT64_MAX;
	else
		rng.credited += bits_credited;
	rng.pending += bits_credited;
	update_state();

	/* First seed: derive the key as soon as the threshold is reached. */
	if (rng.state == RNG_SEEDED && rng.pending >= RNG_SEED_BITS &&
	    rng.credited - rng.pending < RNG_SEED_BITS)
		reseed();
	RNG_UNLOCK(fl);
}

static void rekey_from_stream(uint8_t blk[64])
{
	for (int i = 0; i < 32; i++)
		rng.key[i] = blk[i];
}

/* Caller holds the lock and has checked the state is RNG_SEEDED. */
static void get_bytes_seeded(void *buf, size_t n)
{
	uint8_t *dst = buf;
	uint8_t nonce[12], blk[64];
	uint32_t ctr = 0;

	if (rng.pending >= RNG_RESEED_BITS)
		reseed();

	for (int i = 0; i < 12; i++)
		nonce[i] = i < 8 ? (uint8_t)(rng.calls >> (8 * i)) : 0;
	rng.calls++;

	while (n) {
		size_t take = n < 64 ? n : 64;

		rng_chacha20_block(rng.key, ctr++, nonce, blk);
		for (size_t i = 0; i < take; i++)
			dst[i] = blk[i];
		dst += take;
		n -= take;
		if (ctr == RNG_REKEY_BLOCKS) {
			rng_chacha20_block(rng.key, ctr, nonce, blk);
			rekey_from_stream(blk);
			ctr = 0;
		}
	}
	/* Fast key erasure: next block is never output. */
	rng_chacha20_block(rng.key, ctr, nonce, blk);
	rekey_from_stream(blk);
	wipe(blk, sizeof blk);
}

int rng_get_bytes(void *buf, size_t n)
{
	unsigned long fl;

	if (!buf && n)
		return -2;
	RNG_LOCK(fl);
	if (rng.state != RNG_SEEDED) {
		RNG_UNLOCK(fl);
		return RNG_ERR_NOTSEEDED;
	}
	get_bytes_seeded(buf, n);
	RNG_UNLOCK(fl);
	return 0;
}

/* Best effort bytes before seeding. NOT cryptographically secure. Never reads
 * uninitialised memory: rng is zero-initialised static storage. Does not touch
 * the credit or seed state; only advances the call counter so calls differ. */
static void get_bytes_insecure(uint8_t *dst, size_t n)
{
	struct b2s c;
	static const uint8_t tag[] = "rng-insecure";
	uint8_t k[32], nonce[12], blk[64], cc[8];
	uint32_t ctr = 0;

	for (int i = 0; i < 8; i++)
		cc[i] = (uint8_t)(rng.calls >> (8 * i));
	rng.calls++;
	for (int i = 0; i < 12; i++)
		nonce[i] = 0;
	b2s_init(&c);
	b2s_update(&c, rng.key, 32);
	b2s_update(&c, rng.pool, 32);
	b2s_update(&c, cc, 8);
	b2s_update(&c, tag, sizeof tag - 1);
	b2s_final(&c, k);
	while (n) {
		size_t take = n < 64 ? n : 64;

		rng_chacha20_block(k, ctr++, nonce, blk);
		for (size_t i = 0; i < take; i++)
			dst[i] = blk[i];
		dst += take;
		n -= take;
	}
	wipe(k, sizeof k);
	wipe(blk, sizeof blk);
}

long ax_rng_getrandom(void *buf, size_t n, unsigned flags)
{
	unsigned long fl;
	long ret = (long)n;

	if (n > AX_RNG_GETRANDOM_MAX)
		return -AX_EINVAL;
	if (!buf && n)
		return -AX_EINVAL;
	if (n == 0)
		return 0;
	RNG_LOCK(fl);
	if (rng.state == RNG_SEEDED) {
		get_bytes_seeded(buf, n);
	} else if (flags & AX_RNG_INSECURE) {
		get_bytes_insecure(buf, n);
	} else {
		/*
		 * TODO(blocking getrandom): without AX_RNG_NONBLOCK Linux would
		 * sleep here until seeded. There is no waitqueue yet (needs an
		 * interruptible ax_waitq wait from block_intr, W08/W09), so
		 * both blocking and NONBLOCK return -EAGAIN for now. The
		 * wait goes here: drop the lock, wait for RNG_SEEDED, retry.
		 */
		ret = -AX_EAGAIN;
	}
	RNG_UNLOCK(fl);
	return ret;
}
