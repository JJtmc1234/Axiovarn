/* SPDX-License-Identifier: MIT */
/* Fake virtio DEVICE for host tests (T032). Implements the device side of a split ring
 * (virtio 1.x, section 2.7): reads the avail ring, writes the used ring. It can lie:
 * corrupt used ids, oversized lengths, duplicate completions, NO_NOTIFY.
 * HOST-TESTED infrastructure only. Ring memory comes from tests/host/dma/fake_phys.c. */
#ifndef FAKE_VDEV_H
#define FAKE_VDEV_H
#include <stdint.h>
#include <stddef.h>

#define FVD_MAX_CHAIN 64

struct fvd_req {              /* one chain the driver made available */
	uint16_t head;            /* head descriptor index (= used id to complete with) */
	unsigned ndesc;
	unsigned nreadable, nwritable;
	uint64_t readable_bytes, writable_bytes;
	int      chain_ok;        /* flags/next/addr checks passed (no loops, WRITE only after readable) */
	uint64_t addr[FVD_MAX_CHAIN];
	uint32_t len[FVD_MAX_CHAIN];
	uint16_t flags[FVD_MAX_CHAIN];
};

struct fvd {
	uint16_t qsize;
	uint64_t desc_phys, avail_phys, used_phys;
	uint16_t last_avail;      /* device's private avail cursor */
	uint16_t used_idx;        /* mirror of what we wrote to used->idx */
	unsigned notifies;        /* times the driver notified us */
};

/* Attach to rings the driver under test created (physical addresses, inside the fake arena). */
void fvd_attach(struct fvd *d, uint16_t qsize, uint64_t desc, uint64_t avail, uint64_t used);

/* The driver's notify hook must call this. */
void fvd_notify(struct fvd *d);

/* Device-side: how many chains are available that we have not taken yet (avail->idx - last_avail). */
unsigned fvd_pending(struct fvd *d);
/* Take the next available chain and describe it. Returns 0, or -1 if none. */
int fvd_take(struct fvd *d, struct fvd_req *out);

/* Publish a used element {id,len} and bump used->idx (with the needed ordering).
 * fvd_complete is the honest path; fvd_push_raw lets tests send ANY id/len (corrupt ids,
 * oversized lengths, the same id twice). */
void fvd_complete(struct fvd *d, const struct fvd_req *r, uint32_t len);
void fvd_push_raw(struct fvd *d, uint32_t id, uint32_t len);

/* Set/clear VRING_USED_F_NO_NOTIFY in used->flags. */
void fvd_set_no_notify(struct fvd *d, int on);
/* Ring accessors for assertions. */
uint16_t fvd_avail_idx(struct fvd *d);
uint16_t fvd_avail_flags(struct fvd *d);

/* Write `bytes` into the buffer a descriptor points at (device writes to guest memory). */
void fvd_write_buf(const struct fvd_req *r, unsigned i, const void *src, size_t bytes);
#endif
