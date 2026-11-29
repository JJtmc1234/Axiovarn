/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/drivers/virtio/virtio_net.c - virtio-net (modern PCI) polling driver. Owner: L11-W06.
 * API and limits: ax/virtio_net.h. Built on the shared virtio layer (ax/virtio.h):
 * transport = ax_virtio_*, split rings = ax_vq_*. Nothing the device reports is trusted:
 * rx lengths are range checked, queue cookies are checked against our own slot table. */
#include <ax/virtio_net.h>
#include <ax/virtio.h>
#include <ax/dma.h>
#include <ax/delay.h>
#include <ax/printk.h>
#include <ax/syscall.h>

#define VNET_F_MAC        AX_VIRTIO_BIT(5)
#define VNET_F_STATUS     AX_VIRTIO_BIT(16)
#define VIRTIO_F_VERSION1 AX_VIRTIO_BIT(AX_VIRTIO_F_VERSION_1)
#define VNET_CFG_MAC      0u
#define VNET_CFG_STATUS   6u
#define VNET_S_LINK_UP    1u
#define VNET_RXQ          0u
#define VNET_TXQ          1u

#if defined(AX_VIRTIO_SELFTEST) || defined(AX_VIRTIO_SELFTEST_HOOK)
/* Negative-control knob (selftest builds only): one-shot corruption of the NEXT rx completion
 * as seen by the driver, applied after ax_vq_get, so the rx validation must reject it. */
u32 ax_vnet_selftest_inject;
#endif

static void vnet_zero(void *p, usize n)
{
	u8 *b = p;

	while (n--)
		*b++ = 0;
}

static void vnet_copy(void *d, const void *s, usize n)
{
	u8 *dd = d;
	const u8 *ss = s;

	while (n--)
		*dd++ = *ss++;
}

/* Hand a slot's buffer to the device. Does not kick. */
static int vnet_post(struct ax_vnet *v, struct ax_vnet_slot *s)
{
	struct ax_vq_buf b = { .phys = s->phys, .len = AX_VNET_BUF_LEN, .device_writes = true };
	/* A fresh cookie per post: a duplicate completion of an older post of this slot is stale. */
	void *ck = &s->ck[(u8)(s->gen + 1) & 3u];
	int r = ax_vq_add(v->rxq, &b, 1, ck);

	if (r == 0) {
		s->gen++;
		s->posted = true;
	}
	return r;
}

void ax_vnet_teardown(struct ax_vnet *v)
{
	bool stopped = true;

	if (!v)
		return;
	if (v->live) {
		/* Reset first: the device must stop DMA before the memory goes back. If the reset is
		 * not confirmed the device may still DMA: leak our buffers (and the layer leaks the
		 * rings) on purpose. */
		stopped = (ax_virtio_reset(&v->vdev) == 0);
		ax_virtio_free(&v->vdev);
		v->live = false;
	}
	v->up = false;
	v->rxq = v->txq = NULL;
	if (stopped) {
		if (v->rx_pool)
			ax_dma_free(v->rx_pool, (usize)AX_VNET_RX_BUFS * AX_VNET_BUF_LEN);
		if (v->tx_buf)
			ax_dma_free(v->tx_buf, AX_VNET_BUF_LEN);
	} else {
		printk("virtio-net: reset not confirmed, DMA buffers leaked\n");
	}
	v->rx_pool = NULL;
	v->tx_buf = NULL;
	v->tx_busy = false;
	for (u32 i = 0; i < AX_VNET_RX_BUFS; i++)
		v->slot[i].posted = false;
}

int ax_vnet_probe(const struct ax_pci_dev *pci, struct ax_vnet *v)
{
	u64 want, got = 0, val = 0;
	uint64_t phys = 0;
	int r;
	u32 posted = 0;

	if (!pci || !v)
		return -AX_EINVAL;
	vnet_zero(v, sizeof(*v));
	if (pci->vendor != AX_VNET_VENDOR || pci->device != AX_VNET_DEVICE)
		return -AX_ENODEV;

	r = ax_virtio_probe(pci, NULL, &v->vdev);
	if (r)
		return r < 0 ? r : -AX_ENODEV;
	/* From here the device is live: every failure goes through teardown. */
	v->live = true;

	/* The layer adds VERSION_1 and fails (-ENOTSUP) if a required bit is missing. */
	want = VIRTIO_F_VERSION1 | VNET_F_MAC | VNET_F_STATUS;
	r = ax_virtio_negotiate(&v->vdev, want, VIRTIO_F_VERSION1 | VNET_F_MAC, &got);
	if (r)
		goto fail;
	v->has_status = (got & VNET_F_STATUS) != 0;

	for (u32 i = 0; i < 6; i++) {
		r = ax_virtio_cfg_read(&v->vdev, VNET_CFG_MAC + i, 1, &val);
		if (r)
			goto fail;
		v->mac[i] = (u8)val;
	}

	r = ax_virtio_queue_setup(&v->vdev, VNET_RXQ, 0, &v->rxq);
	if (r)
		goto fail;
	r = ax_virtio_queue_setup(&v->vdev, VNET_TXQ, 0, &v->txq);
	if (r)
		goto fail;

	v->rx_pool = ax_dma_alloc_flags((usize)AX_VNET_RX_BUFS * AX_VNET_BUF_LEN, 4096,
					AX_DMA_32BIT, &phys);
	if (!v->rx_pool) {
		r = -AX_ENOMEM;
		goto fail;
	}
	v->rx_pool_phys = phys;
	v->tx_buf = ax_dma_alloc_flags(AX_VNET_BUF_LEN, 4096, AX_DMA_32BIT, &phys);
	if (!v->tx_buf) {
		r = -AX_ENOMEM;
		goto fail;
	}
	v->tx_phys = phys;

	for (u32 i = 0; i < AX_VNET_RX_BUFS; i++) {
		v->slot[i].virt = v->rx_pool + (usize)i * AX_VNET_BUF_LEN;
		v->slot[i].phys = ax_phys_to_bus(v->rx_pool_phys + (u64)i * AX_VNET_BUF_LEN);
		v->slot[i].posted = false;
	}
	v->tx_phys = ax_phys_to_bus(v->tx_phys);
	for (u32 i = 0; i < AX_VNET_RX_BUFS && ax_vq_free_descs(v->rxq) > 0; i++) {
		if (vnet_post(v, &v->slot[i]) != 0)
			break;
		posted++;
	}
	if (posted == 0) {
		r = -AX_ENOMEM;
		goto fail;
	}

	r = ax_virtio_start(&v->vdev);
	if (r)
		goto fail;
	v->up = true;
	ax_vq_kick(v->rxq);
	printk("virtio-net: mac %02x:%02x:%02x:%02x:%02x:%02x rx_bufs %u status %s\n",
	       v->mac[0], v->mac[1], v->mac[2], v->mac[3], v->mac[4], v->mac[5], posted,
	       v->has_status ? "yes" : "no");
	return 0;

fail:
	ax_vnet_teardown(v);
	return r < 0 ? r : -AX_EIO;
}

const u8 *ax_vnet_mac(const struct ax_vnet *v)
{
	return (v && v->up) ? v->mac : NULL;
}

/* Reap the tx completion if there is one. */
static void vnet_tx_reap(struct ax_vnet *v)
{
	u32 wl = 0;
	void *c = NULL;

	if (!v->tx_busy)
		return;
	if (ax_vq_get(v->txq, &c, &wl) != 0)
		return; /* -EAGAIN: not yet; -EPROTO/-EIO: queue poisoned, the wait will time out */
	if (c == &v->tx_cookie)
		v->tx_busy = false;
	else
		v->st.tx_bad_cookie++; /* not ours; counted, nothing else to do */
}

static bool vnet_tx_done(void *arg)
{
	struct ax_vnet *v = arg;

	vnet_tx_reap(v);
	return !v->tx_busy;
}

int ax_vnet_tx(struct ax_vnet *v, const void *frame, u32 len, u32 timeout_us)
{
	struct ax_vq_buf b;

	if (!v || !v->up || !frame || len < AX_VNET_MIN_FRAME) {
		if (v)
			v->st.tx_rejected++;
		return -AX_EINVAL;
	}
	if (len > AX_VNET_MAX_FRAME) {
		v->st.tx_rejected++;
		return -AX_EMSGSIZE;
	}
	if (v->has_status) {
		u64 st = 0;

		if (ax_virtio_cfg_read(&v->vdev, VNET_CFG_STATUS, 2, &st) != 0) {
			v->st.tx_rejected++;
			return -AX_EIO;
		}
		if (!(st & VNET_S_LINK_UP)) {
			v->st.tx_rejected++;
			return -AX_ENETDOWN;
		}
	}
	/* An earlier timed-out send may still own the buffer. */
	if (v->tx_busy && !ax_poll_until_us(vnet_tx_done, v, timeout_us)) {
		v->st.tx_timeouts++;
		return -AX_ETIMEDOUT;
	}

	vnet_zero(v->tx_buf, AX_VNET_HDR_LEN); /* no offloads: flags, gso_type, num_buffers = 0 */
	vnet_copy(v->tx_buf + AX_VNET_HDR_LEN, frame, len);
	b.phys = v->tx_phys;
	b.len = AX_VNET_HDR_LEN + len;
	b.device_writes = false;
	if (ax_vq_add(v->txq, &b, 1, &v->tx_cookie) != 0) {
		v->st.tx_rejected++;
		return -AX_EIO;
	}
	v->tx_busy = true;
	ax_vq_kick(v->txq);

	if (!ax_poll_until_us(vnet_tx_done, v, timeout_us)) {
		v->st.tx_timeouts++;
		return -AX_ETIMEDOUT;
	}
	v->st.tx_frames++;
	v->st.tx_bytes += len;
	return 0;
}

int ax_vnet_rx(struct ax_vnet *v, void *buf, u32 cap, u32 *len)
{
	struct ax_vnet_slot *s;
	uintptr base, p;
	u32 wl = 0, flen;
	void *c = NULL;
	int ret = 0, gr;

	if (!v || !v->up || !buf || !len)
		return -AX_EINVAL;
	gr = ax_vq_get(v->rxq, &c, &wl);
	if (gr == -AX_EAGAIN)
		return -AX_EAGAIN;
	if (gr != 0) {
		v->st.rx_queue_err++;
		return gr; /* -EPROTO / -EIO: the layer poisoned the queue, nothing to repost */
	}

#if defined(AX_VIRTIO_SELFTEST) || defined(AX_VIRTIO_SELFTEST_HOOK)
	switch (ax_vnet_selftest_inject) {
	case AX_VNET_INJECT_BIG_LEN:   wl = AX_VNET_BUF_LEN + 1; break;
	case AX_VNET_INJECT_SHORT_LEN: wl = AX_VNET_HDR_LEN + AX_VNET_MIN_FRAME - 1; break;
	case AX_VNET_INJECT_BAD_ID:    c = (u8 *)c + 1; break; /* not a slot address */
	default: break;
	}
	ax_vnet_selftest_inject = AX_VNET_INJECT_NONE;
#endif
	base = (uintptr)v->slot;
	p = (uintptr)c;
	s = NULL;
	if (p >= base && p < base + sizeof(v->slot)) {
		struct ax_vnet_slot *cand = &v->slot[(p - base) / sizeof(v->slot[0])];

		if (c == (void *)&cand->ck[cand->gen & 3u] && cand->posted)
			s = cand; /* only the current post of a posted slot is valid */
	}
	if (!s) {
		v->st.rx_bad_cookie++;
		return -AX_EPROTO; /* not the current post of a posted slot: nothing safe to repost */
	}
	s->posted = false;

	if (wl < AX_VNET_HDR_LEN + AX_VNET_MIN_FRAME || wl > AX_VNET_BUF_LEN ||
	    wl - AX_VNET_HDR_LEN > AX_VNET_MAX_FRAME) {
		v->st.rx_bad_len++;
		ret = -AX_EPROTO;
	} else {
		flen = wl - AX_VNET_HDR_LEN;
		*len = flen;
		if (flen > cap) {
			v->st.rx_too_big++;
			ret = -AX_EMSGSIZE;
		} else {
			vnet_copy(buf, s->virt + AX_VNET_HDR_LEN, flen);
			v->st.rx_frames++;
			v->st.rx_bytes += flen;
		}
	}
	if (vnet_post(v, s) != 0)
		v->st.rx_repost_fail++;
	else
		ax_vq_kick(v->rxq);
	return ret;
}

int ax_vnet_stats_get(const struct ax_vnet *v, struct ax_vnet_stats *out)
{
	if (!v || !out)
		return -AX_EINVAL;
	*out = v->st;
	return 0;
}
