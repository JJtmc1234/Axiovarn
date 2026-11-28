/* SPDX-License-Identifier: MIT */
#include "fake_vdev.h"
#include "../dma/fake_phys.h"
#include <string.h>

#define F_NEXT 1u
#define F_WRITE 2u
#define F_INDIRECT 4u

/* spec layouts, little endian (host is x86-64 here) */
struct vdesc { uint64_t addr; uint32_t len; uint16_t flags; uint16_t next; };
struct vavail { uint16_t flags; uint16_t idx; uint16_t ring[]; };
struct vused_el { uint32_t id; uint32_t len; };
struct vused { uint16_t flags; uint16_t idx; struct vused_el ring[]; };

static struct vdesc *D(struct fvd *d) { return fake_phys_phys_to_host(d->desc_phys); }
static struct vavail *A(struct fvd *d) { return fake_phys_phys_to_host(d->avail_phys); }
static struct vused *U(struct fvd *d) { return fake_phys_phys_to_host(d->used_phys); }

void fvd_attach(struct fvd *d, uint16_t qsize, uint64_t desc, uint64_t avail, uint64_t used)
{
	memset(d, 0, sizeof *d);
	d->qsize = qsize; d->desc_phys = desc; d->avail_phys = avail; d->used_phys = used;
}

void fvd_notify(struct fvd *d) { d->notifies++; }

uint16_t fvd_avail_idx(struct fvd *d)
{
	__atomic_thread_fence(__ATOMIC_ACQUIRE);
	return A(d)->idx;
}
uint16_t fvd_avail_flags(struct fvd *d) { return A(d)->flags; }
unsigned fvd_pending(struct fvd *d) { return (uint16_t)(fvd_avail_idx(d) - d->last_avail); }

int fvd_take(struct fvd *d, struct fvd_req *o)
{
	if (!fvd_pending(d))
		return -1;
	memset(o, 0, sizeof *o);
	uint16_t head = A(d)->ring[d->last_avail % d->qsize];
	d->last_avail++;
	o->head = head;
	o->chain_ok = head < d->qsize;
	uint16_t i = head;
	int seen_write = 0;
	while (o->chain_ok) {
		struct vdesc x = D(d)[i];
		if (o->ndesc >= FVD_MAX_CHAIN || o->ndesc >= d->qsize) { o->chain_ok = 0; break; } /* loop */
		if (x.flags & F_INDIRECT) { o->chain_ok = 0; break; }
		o->addr[o->ndesc] = x.addr; o->len[o->ndesc] = x.len; o->flags[o->ndesc] = x.flags;
		o->ndesc++;
		if (x.flags & F_WRITE) { seen_write = 1; o->nwritable++; o->writable_bytes += x.len; }
		else {
			if (seen_write) o->chain_ok = 0;      /* readable after writable is illegal */
			o->nreadable++; o->readable_bytes += x.len;
		}
		if (fake_phys_phys_to_host(x.addr) == NULL && x.len) o->chain_ok = 0;
		if (!(x.flags & F_NEXT)) break;
		i = x.next;
		if (i >= d->qsize) o->chain_ok = 0;
	}
	return 0;
}

void fvd_push_raw(struct fvd *d, uint32_t id, uint32_t len)
{
	struct vused *u = U(d);
	u->ring[d->used_idx % d->qsize].id = id;
	u->ring[d->used_idx % d->qsize].len = len;
	__atomic_thread_fence(__ATOMIC_RELEASE);
	d->used_idx++;
	u->idx = d->used_idx;
}

void fvd_complete(struct fvd *d, const struct fvd_req *r, uint32_t len) { fvd_push_raw(d, r->head, len); }

void fvd_set_no_notify(struct fvd *d, int on) { U(d)->flags = on ? 1 : 0; }

void fvd_write_buf(const struct fvd_req *r, unsigned i, const void *src, size_t bytes)
{
	void *p = fake_phys_phys_to_host(r->addr[i]);
	if (p && bytes <= r->len[i]) memcpy(p, src, bytes);
}
