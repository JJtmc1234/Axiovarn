/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/virtio_net.h - virtio-net driver (T032, owner L11-W06). Modern (1.x) PCI device
 * 0x1AF4:0x1041 only. Polling, no interrupts. Raw Ethernet frames (no network stack yet).
 *
 * Negotiated: VERSION_1 (required), MAC, STATUS. NOT negotiated: offloads, mergeable rx,
 * control queue, multiqueue. One rx queue (0), one tx queue (1).
 * Buffers: AX_VNET_RX_BUFS rx buffers of AX_VNET_BUF_LEN bytes (12-byte virtio_net_hdr plus
 * frame) and one tx buffer, all from ax_dma_alloc_flags(AX_DMA_32BIT).
 * v1 limits: single CPU, not callable from IRQ context, one tx in flight. Return values are
 * 0 or a negative errno: the AX_Exxx values of ax/syscall.h, numerically identical to the plain -errno values of ax/virtio.h and the virtio layer (AX_ENOTSUP == AX_EOPNOTSUPP == 95), so callers can compare them directly.
 *
 * Hooks used (stub these in host tests): ax_virtio_* and ax_vq_* (ax/virtio.h),
 * ax_dma_alloc_flags / ax_dma_free (ax/dma.h), ax_poll_until_us (ax/delay.h), printk. */
#ifndef AX_VIRTIO_NET_H
#define AX_VIRTIO_NET_H

#include <ax/types.h>
#include <ax/pci.h>
#include <ax/virtio.h>

#define AX_VNET_VENDOR     0x1AF4u
#define AX_VNET_DEVICE     0x1041u  /* modern virtio-net */
#define AX_VNET_HDR_LEN    12u      /* struct virtio_net_hdr with VERSION_1 (num_buffers present) */
#define AX_VNET_BUF_LEN    2048u    /* each rx/tx buffer, header included */
#define AX_VNET_RX_BUFS    16u
#define AX_VNET_MIN_FRAME  14u      /* Ethernet header, no FCS */
#define AX_VNET_MAX_FRAME  1514u    /* 14 + 1500 MTU, no FCS */

/* Counters, all u32 and wrapping. */
struct ax_vnet_stats {
	u32 rx_frames, rx_bytes;
	u32 rx_bad_len;     /* device-reported length outside hdr+14 .. hdr+1514: frame dropped */
	u32 rx_too_big;     /* caller buffer smaller than the frame: frame dropped */
	u32 rx_bad_cookie;  /* queue returned something that is not one of our posted buffers */
	u32 rx_queue_err;   /* ax_vq_get failed with an error other than -EAGAIN (queue poisoned) */
	u32 rx_repost_fail; /* a buffer could not be reposted (it is lost until teardown) */
	u32 tx_frames, tx_bytes;
	u32 tx_timeouts;    /* completion not seen within timeout_us */
	u32 tx_bad_cookie;  /* tx queue returned a cookie that is not the tx buffer */
	u32 tx_rejected;    /* bad length, link down, device not up */
};

struct ax_vnet_slot {
	u8 *virt;
	u64 phys;
	bool posted;        /* owned by the device */
	u8 gen;             /* post generation; the cookie of the current post is &ck[gen & 3] */
	u8 ck[4];           /* cookie addresses (contents unused) */
};

struct ax_vnet {
	struct ax_virtio_dev vdev;
	struct ax_virtqueue *rxq, *txq;
	u8 mac[6];
	bool has_status;    /* STATUS negotiated: link state is read from config */
	bool live;          /* ax_virtio_probe succeeded, not yet reset/freed */
	bool up;            /* DRIVER_OK set, not torn down */
	u8 *rx_pool;        /* AX_VNET_RX_BUFS * AX_VNET_BUF_LEN */
	u64 rx_pool_phys;
	struct ax_vnet_slot slot[AX_VNET_RX_BUFS];
	u8 *tx_buf;         /* AX_VNET_BUF_LEN */
	u64 tx_phys;
	bool tx_busy;       /* tx buffer still owned by the device (timed-out send) */
	int tx_cookie;      /* address is the tx cookie */
	struct ax_vnet_stats st;
};

/* Probe and bring up. 0 on success. -AX_ENODEV: not a modern virtio-net function (vendor/device)
 * or the virtio layer reports no device; -AX_EINVAL: NULL argument; -AX_EOPNOTSUPP/-ENOTSUP: device lacks
 * VERSION_1 or MAC (from the virtio layer); -AX_ENOMEM: DMA allocation failed; other -errno from the virtio layer.
 * On any failure everything is released and the device is reset; *v is left unusable. */
int ax_vnet_probe(const struct ax_pci_dev *pci, struct ax_vnet *v);

/* ax_virtio_reset, then free our rx/tx DMA only if the reset was confirmed (else it is leaked on
 * purpose: the device may still DMA), then ax_virtio_free. Safe on a failed or torn down v. */
void ax_vnet_teardown(struct ax_vnet *v);

/* The 6-byte MAC read from device config, NULL if v is NULL or not up. */
const u8 *ax_vnet_mac(const struct ax_vnet *v);

/* Send one Ethernet frame (14..1514 bytes) and wait up to timeout_us for the device to consume it.
 * 0 ok. -AX_EINVAL: NULL, not up, len < 14. -AX_EMSGSIZE: len > 1514. -AX_ENETDOWN: STATUS says
 * link down. -AX_ETIMEDOUT: no completion in time (an earlier timed-out send blocks the buffer
 * until it completes; the frame may still be sent). -AX_EIO: queue error. */
int ax_vnet_tx(struct ax_vnet *v, const void *frame, u32 len, u32 timeout_us);

/* Poll once for a received frame (never blocks). On success copies the frame without the virtio
 * header into buf (at most cap bytes), sets *len and returns 0. -AX_EAGAIN: nothing received.
 * -AX_EMSGSIZE: frame larger than cap, dropped, *len set to its size. Layer errors from ax_vq_get (-EPROTO on the first bad completion, -EIO on every call once poisoned) pass through unchanged (rx_queue_err). -AX_EPROTO: queue returned a cookie that is not the CURRENT post of one of our buffers (also a stale duplicate of an older post; a duplicate the layer maps to a genuinely in-flight chain cannot be told apart) (rx_bad_cookie, nothing reposted). -AX_EPROTO also: device-reported
 * length invalid, frame dropped (counted in rx_bad_len). -AX_EINVAL: bad arguments or not up.
 * The buffer is reposted internally in every case. */
int ax_vnet_rx(struct ax_vnet *v, void *buf, u32 cap, u32 *len);

/* Copy the counters out. 0, or -AX_EINVAL on NULL. */
int ax_vnet_stats_get(const struct ax_vnet *v, struct ax_vnet_stats *out);

#if defined(AX_VIRTIO_SELFTEST) || defined(AX_VIRTIO_SELFTEST_HOOK)
/* Negative control, selftest builds only. Set ax_vnet_selftest_inject to one of the values below;
 * the next ax_vnet_rx() corrupts what it got from the queue and must reject it (BIG_LEN and
 * SHORT_LEN: -AX_EPROTO, rx_bad_len++; BAD_ID: -AX_EPROTO, rx_bad_cookie++), then the knob resets to
 * NONE. If a corrupted completion is accepted, the rx validation is broken. BAD_ID loses that
 * one rx buffer until teardown (nothing is reposted for an unknown cookie). */
enum { AX_VNET_INJECT_NONE = 0, AX_VNET_INJECT_BIG_LEN, AX_VNET_INJECT_SHORT_LEN,
       AX_VNET_INJECT_BAD_ID };
extern u32 ax_vnet_selftest_inject;
#endif

#endif
