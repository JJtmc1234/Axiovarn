/* SPDX-License-Identifier: MIT */
/* Mock virtio layer for host tests of virtio_net.c (T032). Implements ax_virtio_* and ax_vq_* with
 * simple FIFOs (NOT a ring), plus ax_poll_until_us and printk. Device-side control for tests.
 * HOST-TESTED infrastructure only. DMA memory is real: link kernel/mm/dma.c and fake_phys.c. */
#ifndef MOCK_VIRTIO_H
#define MOCK_VIRTIO_H
#include <stddef.h>
#include <stdint.h>

/* 1 when linked with -DMOCK_RING: real virtqueue.c rings with W04's fake_vdev as the device. */
extern const int mock_is_ring;
#define MV_MAXBUF 4
struct mv_chain {                 /* one chain the driver added */
	unsigned nbuf;
	struct { uint64_t phys; uint32_t len; int device_writes; } buf[MV_MAXBUF];
	void *cookie;
};

/* Configure before ax_vnet_probe. mock_reset() restores defaults:
 * vendor/device ok, features VERSION_1|MAC|STATUS, MAC 52:54:00:12:34:56, link up, no failures. */
void mock_reset(void);
void mock_set_features(uint64_t f);
void mock_set_mac(const uint8_t mac[6]);
void mock_set_link(int up);                   /* STATUS bit 0, readable via cfg */
void mock_fail_probe(int err);                /* ax_virtio_probe returns -err (0 = ok) */
void mock_fail_negotiate(int err);
void mock_fail_queue_setup(unsigned index, int err);
void mock_fail_start(int err);
void mock_fail_reset(int err);                /* ax_virtio_reset returns -err */
void mock_fail_vq_add(unsigned q, int err);   /* ax_vq_add returns -err (e.g. 5 = EIO, repost failure) */
void mock_fail_vq_get(unsigned q, int err);   /* ax_vq_get returns -err (71 = EPROTO also poisons the queue) */
void mock_queue_depth(unsigned depth);        /* descriptors per queue (default 32) */

/* Device side. q: 0 rx, 1 tx. */
unsigned mock_pending(unsigned q);                              /* chains added, not yet taken */
int      mock_take(unsigned q, struct mv_chain *out);           /* oldest not-yet-taken chain; 0 or -1 */
int      mock_complete(unsigned q, const struct mv_chain *c, uint32_t len);   /* push {cookie,len} to used FIFO */
int      mock_push_raw(unsigned q, void *cookie, uint32_t len); /* any cookie, e.g. a bogus one */
/* Host pointer of a chain buffer (the driver's DMA memory). */
void    *mock_buf(const struct mv_chain *c, unsigned i);
/* Convenience for rx: take the oldest posted buffer, write 12 zero header bytes + frame, complete with
 * 12 + len (or claimed_len if non-zero). Returns 0 or -1 if no buffer is posted. */
int      mock_deliver_rx(const void *frame, size_t len, uint32_t claimed_len);

/* tx completion: while on, the mock completes each tx chain from inside ax_poll_until_us (the driver
 * waits there). stall = never complete (timeout test). Default: auto-complete on. */
void     mock_tx_autocomplete(int on);
/* The last tx chain's bytes as the device saw them (header + frame, flattened). */
size_t   mock_last_tx(uint8_t *dst, size_t cap);

/* Counters. */
unsigned mock_kicks(unsigned q);
unsigned mock_resets(void);
unsigned mock_frees(void);                    /* ax_virtio_free calls */
unsigned mock_starts(void);
unsigned mock_polls(void);                    /* ax_poll_until_us calls */
uint32_t mock_last_timeout_us(void);
unsigned mock_outstanding(unsigned q);        /* descriptors owned by the device now (added - used) */
#endif
