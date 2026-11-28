/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/drivers/virtio/virtqueue.h - internal interface of the split virtqueue (T032, L11-W02).
 * The public ax_vq_* API (add/kick/get/poisoned/free_descs/size/index/set_callback) is in
 * <ax/virtio.h> (L11-W01). This header adds what only the transport (virtio_pci.c) and host
 * tests need. v1: polling only, single CPU, not IRQ safe, no indirect descriptors, no event idx. */
#ifndef AX_VIRTQUEUE_H
#define AX_VIRTQUEUE_H
#include <ax/virtio.h>

/* Transport hook: write the queue index to the notify register. */
typedef void (*ax_vq_notify_fn)(void *ctx, u16 queue_index);

/* Create a queue. size: power of two, 1..AX_VQ_MAX_SIZE (4096). Ring memory comes from
 * ops->dma_alloc(ctx, bytes, 4096, &phys) (zeroed, contiguous, < 4 GiB); ops must outlive the
 * queue and provide dma_alloc, dma_free and barrier. Returns 0, -EINVAL or -ENOMEM; *out is NULL
 * on error. */
int  ax_vq_create(struct ax_virtqueue **out, const struct ax_virtio_ops *ops, u16 index, u16 size,
                  ax_vq_notify_fn notify, void *notify_ctx);
/* Free the queue. NULL-safe. device_quiesced: true after a CONFIRMED device reset (or if the
 * queue was never enabled): the ring memory is freed, poisoned or not. false (reset not confirmed,
 * -ETIMEDOUT): the device may still DMA into the rings, so they are leaked on purpose and only the
 * bookkeeping is freed. */
void ax_vq_destroy(struct ax_virtqueue *vq, bool device_quiesced);
/* Mark the queue poisoned (virtio_pci.c calls this when a reset is not confirmed). */
void ax_vq_poison(struct ax_virtqueue *vq);
/* Bus addresses of the three rings, to program into the device. */
void ax_vq_ring_phys(const struct ax_virtqueue *vq, u64 *desc, u64 *avail, u64 *used);

/* Counters for bad device behaviour. */
struct ax_vq_stats { u64 added, completed, kicks, notifies_suppressed, bad_id, bad_idx, bad_len; };
void ax_vq_get_stats(const struct ax_virtqueue *vq, struct ax_vq_stats *out);
#endif
