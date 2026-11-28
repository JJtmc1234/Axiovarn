/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Kernel CSPRNG (T020). Interface frozen by L16; owner L16-W02.
 *
 * Seed states: 0 unseeded (no credited entropy), 1 weak (some credited entropy,
 * below RNG_SEED_BITS), 2 seeded (>= RNG_SEED_BITS credited). rng_get_bytes
 * produces output only in state 2 and returns RNG_ERR_NOTSEEDED before that.
 *
 * Concurrency: the core has no lock of its own. rng_init, rng_add_entropy and
 * rng_get_bytes MUST be called with interrupts disabled or by one CPU at a time.
 * Hook point: define RNG_LOCK(flags)/RNG_UNLOCK(flags) before including this
 * header (e.g. irqsave/irqrestore once T006/T008 land); `flags` is an
 * `unsigned long` local. Kernel builds default to interrupt-disable (one CPU
 * only; SMP needs a real spinlock). Host builds default to a no-op.
 *
 * rng_init takes no lock and is early-boot only: if it is ever called after SMP
 * is up, the caller must serialize it against all other rng_* calls.
 *
 * Design limits: seeded at >= 256 credited bits; credit is capped at 8 bits
 * per input byte; credit is the caller's claim and is never verified. The
 * pool is a BLAKE2s-256 chain, output is ChaCha20 with fast key erasure.
 */
#ifndef AX_RANDOM_H
#define AX_RANDOM_H

#include <stddef.h>
#include <stdint.h>

/* Kernel (freestanding) builds default to irq-save/restore; see random_lock.h. */
#if !defined(RNG_LOCK) && !defined(AX_HOST_TEST) && !__STDC_HOSTED__
#include <ax/random_lock.h>
#endif

#ifndef RNG_LOCK
#define RNG_LOCK(flags)   ((void)((flags) = 0))
#define RNG_UNLOCK(flags) ((void)(flags))
#endif

#define RNG_SEED_BITS      256u   /* credited bits needed for state 2 */
#define RNG_RESEED_BITS    256u   /* fresh credited bits that trigger a reseed */
#define RNG_ERR_NOTSEEDED  (-1)

#define RNG_UNSEEDED 0u
#define RNG_WEAK     1u
#define RNG_SEEDED   2u

/* Frozen interface */
void     rng_init(void);                         /* early boot; resets to unseeded */
void     rng_add_entropy(const void *p, size_t n, unsigned bits_credited);
int      rng_get_bytes(void *buf, size_t n);     /* 0 ok, <0 not seeded yet */
unsigned rng_seed_state(void);                   /* 0 unseeded, 1 weak, 2 seeded */
uint64_t rng_hw_source_mask(void);               /* which sources worked */

/*
 * ADDITIVE (proposed to L16, siblings notified; no frozen call changed):
 * rng_set_hw_source_mask: the boot seeding code (W03) records which hardware
 * sources worked so rng_hw_source_mask() can report them. Bit meaning is
 * defined by W01/W03, the core only stores it.
 * rng_chacha20_block: RFC 8439 block function, exported for known-answer tests.
 */
void rng_set_hw_source_mask(uint64_t mask);
void rng_chacha20_block(const uint8_t key[32], uint32_t counter,
			const uint8_t nonce[12], uint8_t out[64]);
/* BLAKE2s-256 (RFC 7693, unkeyed) one-shot, exported for known-answer tests. */
void rng_blake2s(const void *data, size_t n, uint8_t out[32]);

/*
 * ADDITIVE (L16, for L05's getrandom handler): flags have the same values as
 * Linux GRND_*. The caller validates flags and chunks copy-out (n <= 256).
 * Errors are -AX_EINVAL / -AX_EAGAIN from <ax/syscall.h>.
 *   n > AX_RNG_GETRANDOM_MAX         -> -AX_EINVAL (also NULL buf with n > 0)
 *   seeded (state 2)                 -> fills buf, returns n
 *   unseeded + AX_RNG_INSECURE       -> fills buf, returns n. These bytes are
 *                                       NOT cryptographically secure: they are
 *                                       a hash of whatever the pool holds plus
 *                                       a counter, and are predictable if little
 *                                       or no entropy was added. Never use them
 *                                       for keys, nonces or tokens.
 *   unseeded, no INSECURE            -> -AX_EAGAIN, with or without NONBLOCK.
 *                                       Blocking is not implemented (no
 *                                       waitqueue yet); see the TODO in random.c.
 * AX_RNG_RANDOM is accepted and ignored (one pool). RNG_LOCK/RNG_UNLOCK apply.
 */
#define AX_RNG_NONBLOCK      1u
#define AX_RNG_RANDOM        2u
#define AX_RNG_INSECURE      4u
#define AX_RNG_GETRANDOM_MAX 256u
long ax_rng_getrandom(void *buf, size_t n, unsigned flags);

#endif
