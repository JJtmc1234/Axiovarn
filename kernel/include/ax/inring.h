/* SPDX-License-Identifier: GPL-3.0-only */
/* Console input: SPSC byte ring + multi-source read API. (L03-W09, T007) */
#ifndef AX_INRING_H
#define AX_INRING_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

/*
 * ax_ring: fixed-size single-producer / single-consumer byte ring.
 * Lock-free. The producer may be an IRQ handler; the consumer runs in
 * thread/idle context. Exactly ONE producer and ONE consumer per ring.
 * Capacity is a power of two; usable bytes = size (head/tail are free-running).
 *
 * OVERFLOW POLICY: drop-newest. If the ring is full, ax_ring_put() discards
 * the incoming byte, returns 0 and increments the drop counter. Buffered
 * (older) input is never overwritten, so the producer never touches the
 * consumer's index. ax_ring_drops() reports losses.
 */
#define AX_RING_SIZE 256u /* must be a power of two */

struct ax_ring {
    uint8_t buf[AX_RING_SIZE];
    _Atomic uint32_t head; /* written by producer only */
    _Atomic uint32_t tail; /* written by consumer only */
    _Atomic uint32_t drops;
};

void   ax_ring_init(struct ax_ring *r);
int    ax_ring_put(struct ax_ring *r, uint8_t c);   /* producer; 1 ok, 0 dropped */
int    ax_ring_get(struct ax_ring *r, uint8_t *c);  /* consumer; 1 ok, 0 empty */
size_t ax_ring_count(const struct ax_ring *r);
uint32_t ax_ring_drops(const struct ax_ring *r);

/*
 * Console input: one ring per producer so each ring stays single-producer.
 * Serial RX (W02) calls ax_conin_put(AX_CONIN_SERIAL, c) and the PS/2
 * keyboard (W08) calls ax_conin_put(AX_CONIN_KBD, c), each from its own IRQ
 * Do not call one source from two contexts that can preempt
 * each other.
 */
enum ax_conin_src { AX_CONIN_SERIAL = 0, AX_CONIN_KBD = 1, AX_CONIN_NSRC };

void ax_conin_init(void);
int  ax_conin_put(enum ax_conin_src src, uint8_t c);

/* Non-blocking: copy up to n bytes into buf, return count (0 if none).
 * Sources are drained round-robin starting after the last one served, so a
 * flooding source cannot starve the other. */
size_t ax_conin_read(void *buf, size_t n);

/* Per-source variants (e.g. ttyS0 reads the serial ring only). Non-blocking,
 * touch only the given ring, never the others or the round-robin cursor.
 * Single consumer PER RING: ax_conin_read() (all rings) and ax_conin_read_src()
 * on the same ring must not run concurrently. Deciding which consumer owns
 * which ring (the "claim" logic) lives in W01's console.c, not here.
 * Invalid src: read returns 0, avail returns 0. */
size_t ax_conin_read_src(enum ax_conin_src src, void *buf, size_t n);
size_t ax_conin_avail_src(enum ax_conin_src src);
/* Blocking per-source read: waits (via the hooks below) until THAT ring has
 * data, then behaves like ax_conin_read_src(). Returns 0 only if n == 0 or
 * src is invalid. wake() fires for any source, so wait() may return for
 * another source's byte; the loop simply re-checks. */
size_t ax_conin_read_src_blocking(enum ax_conin_src src, void *buf, size_t n);

/* Bytes currently available across all sources. */
size_t ax_conin_avail(void);
/* Total bytes dropped on overflow across all sources. */
uint32_t ax_conin_drops(void);

/*
 * Blocking read hook for the scheduler (T008). Until installed, blocking
 * reads spin-poll. The scheduler installs:
 *   wait():   called when a read found no data. LOST-WAKEUP RULE: a byte may
 *             arrive (and wake() run) between that empty read and wait().
 *             wait() must therefore either (a) re-check ax_conin_avail() with
 *             interrupts disabled before sleeping, or (b) consume a
 *             wake-pending flag set by wake(), or (c) just return so the
 *             caller re-polls. It must never sleep unconditionally.
 *   wake():   called by ax_conin_put() after a byte was stored (may be NULL).
 *             Runs in the producer's (possibly IRQ) context: keep it short.
 * Hooks are plain statics: install them with ax_conin_set_hooks() BEFORE
 * enabling the source IRQs (not safe against a concurrent ax_conin_put).
 *
 * CONSUMERS: exactly one consumer context at a time. ax_conin_read() keeps
 * unsynchronised round-robin state, so concurrent readers need external
 * locking. ax_conin_avail() and ax_ring_count() are snapshots: a producer
 * may add bytes right after they return.
 */
struct ax_conin_hooks {
    void (*wait)(void);
    void (*wake)(void);
};
void ax_conin_set_hooks(const struct ax_conin_hooks *h);

/* Blocking: waits until at least one byte is available, then behaves like
 * ax_conin_read(). Returns 0 only if n == 0. */
size_t ax_conin_read_blocking(void *buf, size_t n);

#endif
