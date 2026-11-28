/* SPDX-License-Identifier: GPL-3.0-only */
/* virtio_pci.h - PRIVATE interface of the virtio transport (T032, L11-W03). Not part of ax/virtio.h.
 * Public API and contract: <ax/virtio.h> v0.2. */
#ifndef AX_VIRTIO_PCI_H
#define AX_VIRTIO_PCI_H

#include <ax/virtio.h>

/* Attach to already mapped registers (used by ax_virtio_probe after it mapped the BARs, and
 * directly by host tests and non-PCI buses). Zeroes *out, then: reset (bounded by
 * reset_timeout_us), set ACKNOWLEDGE | DRIVER, read num_queues and the offered features
 * (64 bit). ops NULL selects ax_virtio_default_ops().
 *   regs->common (>= AX_VIRTIO_COMMON_LEN bytes) and regs->notify (notify_len >= 2) are required;
 *   isr and devcfg may be NULL. Returns 0, -EINVAL (bad arguments, unusable regions) or
 *   -ETIMEDOUT (reset not confirmed; *out is still filled so the caller can ax_virtio_free it). */
int ax_virtio_attach(struct ax_virtio_dev *out, const struct ax_virtio_ops *ops,
                     u16 device_type, const struct ax_virtio_regions *regs);

/* The transport uses virtqueue.h (L11-W02): ax_vq_create(out, ops, index, size, notify_cb, ctx),
 * ax_vq_destroy, ax_vq_ring_phys, ax_vq_poison. */
#include "virtqueue.h"

#endif
