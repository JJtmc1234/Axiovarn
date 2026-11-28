/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/drivers/virtio/virtqueue.c - virtio 1.x split virtqueue (T032, L11-W02).
 *
 * Layout in ONE ops->dma_alloc block (kernel default: ax_dma_alloc_flags(AX_DMA_32BIT), zeroed):
 *   desc  [N] 16 bytes each, offset 0
 *   avail      u16 flags, u16 idx, u16 ring[N], (u16 used_event unused)
 *   used       u16 flags, u16 idx, {u32 id, u32 len} ring[N], (u16 avail_event unused)
 * all little endian (x86-64 is LE; a BE port must byte-swap in the accessors).
 *
 * Ordering: ring entry and descriptors are written, ax_wmb(), then avail idx; ax_mb() before
 * the notify decision; ax_rmb() after reading used idx and before reading used ring entries.
 *
 * The device is not trusted: used ids must be < N and in flight, used idx may not run more
 * than N ahead, and the written length may not exceed the chain's
 * device-writable bytes. Offences are counted in ax_vq_stats and poison the queue.
 *
 * Poison: once the device breaks the protocol (bad used id, id not in flight, len over the
 * writable bytes, used idx too far ahead) or the transport fails a reset, the queue is poisoned:
 * ax_vq_add and ax_vq_get fail with -EIO and nothing more is consumed. ax_vq_destroy frees
 * or leaks the rings depending only on whether the device is quiesced, never on poison.
 *
 * NOT IRQ safe, single CPU only (v1, like the PMM and ax_dma_*). Polling, no event idx, no
 * indirect descriptors. */
#include <ax/types.h>
#include <ax/alloc.h>
#include "virtqueue.h"

#define VQ_DESC_F_NEXT   1u
#define VQ_DESC_F_WRITE  2u
#define VQ_USED_F_NO_NOTIFY 1u
#define VQ_EIO     5
#define VQ_EAGAIN  11
#define VQ_ENOMEM  12
#define VQ_EINVAL  22
#define VQ_ENOSPC  28
#define VQ_EPROTO  71
#define VQ_ENOTSUP 95

struct vq_desc { u64 addr; u32 len; u16 flags; u16 next; };
struct vq_used_elem { u32 id; u32 len; };

struct ax_virtqueue {
    const struct ax_virtio_ops *ops;
    u16 index, size, mask;
    volatile struct vq_desc *desc;
    volatile u16 *avail_idx, *avail_ring;
    volatile u16 *used_flags, *used_idx;
    volatile struct vq_used_elem *used_ring;
    u64 desc_phys, avail_phys, used_phys;
    void *mem;
    usize mem_size;
    u16 free_head;           /* free descriptor list, linked through desc.next */
    u16 num_free;
    u16 avail_shadow;        /* driver's copy of avail idx */
    u16 last_used;           /* next used idx to consume */
    bool poisoned;
    ax_vq_notify_fn notify;
    void *notify_ctx;
    void **cookie;           /* [size], by head index */
    u16 *chain_len;          /* [size], 0 = not in flight */
    u32 *writable;           /* [size], device-writable bytes of the chain */
    struct ax_vq_stats stats;
};

static usize align_up(usize v, usize a) { return (v + a - 1) & ~(a - 1); }

int ax_vq_create(struct ax_virtqueue **out, const struct ax_virtio_ops *ops, u16 index, u16 size,
                 ax_vq_notify_fn notify, void *notify_ctx)
{
    if (!out)
        return -VQ_EINVAL;
    *out = NULL;
    if (!ops || !ops->dma_alloc || !ops->dma_free || !ops->barrier)
        return -VQ_EINVAL;
    if (size == 0 || (size & (size - 1)) != 0 || size > AX_VQ_MAX_SIZE)
        return -VQ_EINVAL;

    usize n = size;
    usize off_avail = 16 * n;
    usize off_used  = align_up(off_avail + 6 + 2 * n, 4);
    usize total     = off_used + 6 + 8 * n;

    /* One allocation for bookkeeping: struct + cookie[n] + writable[n] + chain_len[n]. */
    usize meta = sizeof(struct ax_virtqueue) + 8 + n * sizeof(void *) + n * sizeof(u32) + n * sizeof(u16);
    char *m = ax_alloc(meta);       /* zeroed */
    if (!m)
        return -VQ_ENOMEM;
    struct ax_virtqueue *vq = (struct ax_virtqueue *)m;
    u64 phys = 0;
    void *ring = ops->dma_alloc(ops->ctx, total, 4096, &phys);   /* zeroed, < 4 GiB, contiguous */
    if (!ring) {
        ax_free(m);
        return -VQ_ENOMEM;
    }

    char *p = m + sizeof(*vq);
    p = (char *)(((uintptr)p + 7) & ~(uintptr)7);
    vq->cookie    = (void **)p;   p += n * sizeof(void *);
    vq->writable  = (u32 *)p;     p += n * sizeof(u32);
    vq->chain_len = (u16 *)p;

    vq->ops = ops;
    vq->index = index; vq->size = size; vq->mask = (u16)(size - 1);
    vq->mem = ring; vq->mem_size = total;
    vq->desc_phys  = phys;
    vq->avail_phys = phys + off_avail;
    vq->used_phys  = phys + off_used;
    char *r = ring;
    vq->desc        = (volatile struct vq_desc *)r;
    vq->avail_idx   = (volatile u16 *)(r + off_avail) + 1;
    vq->avail_ring  = (volatile u16 *)(r + off_avail) + 2;
    vq->used_flags  = (volatile u16 *)(r + off_used);
    vq->used_idx    = vq->used_flags + 1;
    vq->used_ring   = (volatile struct vq_used_elem *)(r + off_used + 4);
    vq->notify = notify; vq->notify_ctx = notify_ctx;

    for (u16 i = 0; i < size; i++)
        vq->desc[i].next = (u16)(i + 1);   /* free list; the last link is never followed */
    vq->free_head = 0;
    vq->num_free = size;
    *out = vq;
    return 0;
}

void ax_vq_destroy(struct ax_virtqueue *vq, bool device_quiesced)
{
    if (!vq)
        return;
    /* Ring memory is freed only when the device is known to be quiet (confirmed reset, or the
     * queue was never enabled). Otherwise it may still DMA into the rings: leak them on purpose.
     * Poisoned or not makes no difference; only the device state decides. */
    if (device_quiesced)
        vq->ops->dma_free(vq->ops->ctx, vq->mem, vq->mem_size);
    ax_free(vq);
}

void ax_vq_ring_phys(const struct ax_virtqueue *vq, u64 *desc, u64 *avail, u64 *used)
{
    if (desc)  *desc  = vq->desc_phys;
    if (avail) *avail = vq->avail_phys;
    if (used)  *used  = vq->used_phys;
}

u16 ax_vq_size(const struct ax_virtqueue *vq) { return vq->size; }
unsigned ax_vq_index(const struct ax_virtqueue *vq) { return vq->index; }
unsigned ax_vq_free_descs(const struct ax_virtqueue *vq) { return vq->num_free; }
bool ax_vq_poisoned(const struct ax_virtqueue *vq) { return vq->poisoned; }
void ax_vq_poison(struct ax_virtqueue *vq) { if (vq) vq->poisoned = true; }

void ax_vq_get_stats(const struct ax_virtqueue *vq, struct ax_vq_stats *out)
{
    if (out)
        *out = vq->stats;
}

int ax_vq_add(struct ax_virtqueue *vq, const struct ax_vq_buf *bufs, unsigned n, void *cookie)
{
    if (!vq)
        return -VQ_EINVAL;
    if (vq->poisoned)
        return -VQ_EIO;
    if (!bufs || n == 0 || n > AX_VQ_MAX_CHAIN || n > vq->size || !cookie)
        return -VQ_EINVAL;
    for (unsigned i = 0; i < n; i++)
        if (bufs[i].len == 0 || bufs[i].phys == 0)
            return -VQ_EINVAL;
    if (n > vq->num_free)
        return -VQ_ENOSPC;

    u16 head = vq->free_head;
    u16 cur = head;
    u32 wr = 0;
    for (unsigned i = 0; i < n; i++) {
        volatile struct vq_desc *d = &vq->desc[cur];
        u16 next = d->next;             /* free-list link, driver owned while the desc is free */
        u16 flags = 0;
        d->addr = bufs[i].phys;     /* bus address (== physical on this kernel) */
        d->len = bufs[i].len;
        if (bufs[i].device_writes) {
            flags |= VQ_DESC_F_WRITE;
            wr += bufs[i].len;
        }
        if (i + 1 < n)
            flags |= VQ_DESC_F_NEXT;    /* chain follows free-list order; d->next already holds it */
        else
            vq->free_head = next;       /* list successor of the last descriptor taken */
        d->flags = flags;
        cur = next;
    }
    vq->num_free = (u16)(vq->num_free - n);
    vq->cookie[head] = cookie;
    vq->chain_len[head] = (u16)n;
    vq->writable[head] = wr;

    vq->avail_ring[vq->avail_shadow & vq->mask] = head;
    vq->ops->barrier(vq->ops->ctx, AX_VIRTIO_BARRIER_WRITE);         /* descriptors and ring slot before the index */
    vq->avail_shadow++;
    *vq->avail_idx = vq->avail_shadow;
    vq->stats.added++;
    return 0;
}

void ax_vq_kick(struct ax_virtqueue *vq)
{
    if (!vq)
        return;
    vq->ops->barrier(vq->ops->ctx, AX_VIRTIO_BARRIER_FULL);          /* avail idx store before reading the device's flags */
    vq->stats.kicks++;
    if (*vq->used_flags & VQ_USED_F_NO_NOTIFY) {
        vq->stats.notifies_suppressed++;
        return;
    }
    if (vq->notify)
        vq->notify(vq->notify_ctx, vq->index);
}

/* Return the chain starting at head to the free list. Walks only as many descriptors as the
 * driver recorded, so a device scribbling on the table cannot make it loop. */
static void free_chain(struct ax_virtqueue *vq, u16 head)
{
    u16 n = vq->chain_len[head];
    u16 cur = head, last = head;
    for (u16 i = 0; i < n; i++) {
        last = cur;
        cur = (u16)(vq->desc[cur].next & vq->mask);
    }
    vq->desc[last].next = vq->free_head;
    vq->free_head = head;
    vq->num_free = (u16)(vq->num_free + n);
    vq->chain_len[head] = 0;
    vq->cookie[head] = NULL;
    vq->writable[head] = 0;
}

int ax_vq_get(struct ax_virtqueue *vq, void **cookie, u32 *len)
{
    if (!vq)
        return -VQ_EINVAL;
    if (vq->poisoned)
        return -VQ_EIO;
    u16 dev_idx = *vq->used_idx;
    vq->ops->barrier(vq->ops->ctx, AX_VIRTIO_BARRIER_READ);         /* idx before ring entries */
    u16 pending = (u16)(dev_idx - vq->last_used);
    if (pending == 0)
        return -VQ_EAGAIN;
    if (pending > vq->size) {           /* more completions than slots: device is lying */
        vq->stats.bad_idx++;
        vq->poisoned = true;
        return -VQ_EPROTO;
    }
    u32 id = vq->used_ring[vq->last_used & vq->mask].id;
    u32 l  = vq->used_ring[vq->last_used & vq->mask].len;
    if (id >= vq->size || vq->chain_len[id] == 0) {
        vq->stats.bad_id++;
        vq->poisoned = true;
        return -VQ_EPROTO;              /* nothing consumed */
    }
    if (l > vq->writable[id]) {
        vq->stats.bad_len++;
        vq->poisoned = true;
        return -VQ_EPROTO;
    }
    void *c = vq->cookie[id];
    free_chain(vq, (u16)id);
    vq->last_used++;
    vq->stats.completed++;
    if (cookie)
        *cookie = c;
    if (len)
        *len = l;
    return 0;
}

int ax_vq_set_callback(struct ax_virtqueue *vq, void (*cb)(struct ax_virtqueue *, void *), void *arg)
{
    (void)vq; (void)cb; (void)arg;
    return -VQ_ENOTSUP;                 /* v1 is polling only; cb is never called */
}
