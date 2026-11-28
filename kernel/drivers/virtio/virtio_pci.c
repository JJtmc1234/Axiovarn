/* SPDX-License-Identifier: GPL-3.0-only */
/* virtio_pci.c - modern (virtio 1.x) PCI transport and device lifecycle (T032, L11-W03).
 *
 * Contract: <ax/virtio.h> v0.2. Every register access, delay, clock read, DMA allocation and barrier
 * goes through struct ax_virtio_ops (ax_virtio_default_ops() on the kernel), so host tests can put a
 * fake device under this code. Capabilities are found with ax_pci_next_vendor_cap/ax_pci_virtio_cap;
 * a malformed capability is skipped (virtio 1.x 4.1.4), never treated as the end of the list.
 * MODERN ONLY: a function without modern capabilities (transitional-only) gets -ENODEV.
 * Polling only, single CPU, not callable from IRQ context. */
#include <ax/types.h>
#include <ax/pci.h>
#include <ax/syscall.h>   /* AX_E* */
#include <ax/virtio.h>
#include "virtio_pci.h"

#define CFG_GEN_TRIES    8
#define RESET_POLL_US    100u
#define NOTIFY_MIN_LEN   2u

#define E(x) (-(AX_##x))

/* ---- register helpers through the ops table ---- */
static inline u64 rd(const struct ax_virtio_dev *d, const void *base, u32 off, u8 w)
{
	return d->ops->mmio_read(d->ops->ctx, (const u8 *)base + off, w);
}
static inline void wr(const struct ax_virtio_dev *d, void *base, u32 off, u8 w, u64 v)
{
	d->ops->mmio_write(d->ops->ctx, (u8 *)base + off, w, v);
}
#define CRD(d, off, w)    rd((d), (d)->regs.common, (off), (w))
#define CWR(d, off, w, v) wr((d), (d)->regs.common, (off), (w), (v))

/* 64-bit ring addresses are written as two 32-bit halves, low first (spec allows it). */
static void cwr64(const struct ax_virtio_dev *d, u32 off, u64 v)
{
	CWR(d, off, 4, (u32)v);
	CWR(d, off + 4, 4, (u32)(v >> 32));
}

u8 ax_virtio_status(const struct ax_virtio_dev *d)
{
	return (d && d->ops && d->regs.common) ? (u8)CRD(d, AX_VIRTIO_COMMON_STATUS, 1) : 0;
}

u64 ax_virtio_now_us(const struct ax_virtio_dev *d) { return d->ops->now_us(d->ops->ctx); }
void ax_virtio_delay_us(const struct ax_virtio_dev *d, u32 us) { d->ops->delay_us(d->ops->ctx, us); }

static void set_status(struct ax_virtio_dev *d, u8 s)
{
	CWR(d, AX_VIRTIO_COMMON_STATUS, 1, s);
	d->status = s;
}

static u8 hw_status(const struct ax_virtio_dev *d)
{
	return (u8)CRD(d, AX_VIRTIO_COMMON_STATUS, 1);
}

/* ---- notify callbacks ----
 * ax_vq_create takes a callback (ctx, index). Each set-up queue gets a slot holding the ops and the
 * notify register address; the slot is released when the queue is destroyed in ax_virtio_free. */
#define NOTIFY_SLOTS 32
static struct notify_slot {
	const struct ax_virtio_dev *owner;   /* NULL = free */
	u16 index;
	const struct ax_virtio_ops *ops;
	void *addr;
} slots[NOTIFY_SLOTS];

static void notify_cb(void *ctx, u16 index)
{
	const struct notify_slot *sl = ctx;
	sl->ops->mmio_write(sl->ops->ctx, sl->addr, 2, index);
}

static struct notify_slot *slot_get(const struct ax_virtio_dev *d, u16 index)
{
	for (unsigned i = 0; i < NOTIFY_SLOTS; i++)
		if (slots[i].owner == d && slots[i].index == index)
			return &slots[i];
	return NULL;
}

static struct notify_slot *slot_alloc(const struct ax_virtio_dev *d, u16 index, void *addr)
{
	for (unsigned i = 0; i < NOTIFY_SLOTS; i++) {
		if (!slots[i].owner) {
			slots[i] = (struct notify_slot){ d, index, d->ops, addr };
			return &slots[i];
		}
	}
	return NULL;
}

/* ---- reset / fail / free ---- */

int ax_virtio_reset(struct ax_virtio_dev *d)
{
	if (!d || !d->ops || !d->regs.common)
		return E(EINVAL);
	set_status(d, 0);
	u32 timeout = d->reset_timeout_us ? d->reset_timeout_us : AX_VIRTIO_DEFAULT_RESET_TIMEOUT_US;
	u64 start = ax_virtio_now_us(d);
	/* The step cap keeps the loop finite even if a broken clock never advances. */
	u32 max_steps = timeout / RESET_POLL_US + 2;
	for (u32 i = 0; i < max_steps; i++) {
		if (hw_status(d) == 0) {
			d->rings_leaked = false;   /* device is quiescent: the rings may be freed */
			/* Queues are dead from here on (contract): the caller must not use them again
			 * and ax_virtio_free releases them. */
			return 0;
		}
		if (ax_virtio_now_us(d) - start >= timeout)
			break;
		ax_virtio_delay_us(d, RESET_POLL_US);
	}
	/* Not confirmed: the device may still DMA. Poison the queues, free nothing. */
	d->rings_leaked = true;
	for (unsigned i = 0; i < AX_VIRTIO_MAX_QUEUES; i++)
		if (d->queues[i])
			ax_vq_poison(d->queues[i]);
	return E(ETIMEDOUT);
}

int ax_virtio_fail(struct ax_virtio_dev *d)
{
	if (!d || !d->ops || !d->regs.common)
		return E(EINVAL);
	set_status(d, (u8)(d->status | AX_VIRTIO_STATUS_FAILED));
	return ax_virtio_reset(d);
}

int ax_virtio_free(struct ax_virtio_dev *d)
{
	if (!d)
		return E(EINVAL);
	/* Only after a confirmed reset (shadow status 0, no leak mark). */
	if (d->rings_leaked || d->status != 0)
		return E(EBUSY);
	for (unsigned i = 0; i < AX_VIRTIO_MAX_QUEUES; i++) {
		if (d->queues[i]) {
			ax_vq_destroy(d->queues[i], true);   /* confirmed reset (checked above) */
			d->queues[i] = NULL;
		}
		struct notify_slot *sl = slot_get(d, (u16)i);
		if (sl)
			sl->owner = NULL;
	}
	return 0;
}

/* ---- attach ---- */

static u64 read_features(const struct ax_virtio_dev *d)
{
	CWR(d, AX_VIRTIO_COMMON_DFSELECT, 4, 0);
	u64 lo = (u32)CRD(d, AX_VIRTIO_COMMON_DF, 4);
	CWR(d, AX_VIRTIO_COMMON_DFSELECT, 4, 1);
	u64 hi = (u32)CRD(d, AX_VIRTIO_COMMON_DF, 4);
	return lo | (hi << 32);
}

int ax_virtio_attach(struct ax_virtio_dev *out, const struct ax_virtio_ops *ops,
                     u16 device_type, const struct ax_virtio_regions *regs)
{
	if (!out || !regs || !regs->common || !regs->notify || regs->notify_len < NOTIFY_MIN_LEN)
		return E(EINVAL);
	if (regs->devcfg_len && !regs->devcfg)
		return E(EINVAL);
	if (!ops)
		ops = ax_virtio_default_ops();
	if (!ops->mmio_read || !ops->mmio_write || !ops->now_us || !ops->delay_us ||
	    !ops->dma_alloc || !ops->dma_free || !ops->virt_to_phys || !ops->barrier)
		return E(EINVAL);

	u8 *p = (u8 *)out;
	for (usize i = 0; i < sizeof *out; i++)
		p[i] = 0;
	out->ops = ops;
	out->regs = *regs;
	out->device_type = device_type;
	out->reset_timeout_us = AX_VIRTIO_DEFAULT_RESET_TIMEOUT_US;
	out->feature_mask = ~0ull;

	int rc = ax_virtio_reset(out);
	if (rc)
		return rc;
	set_status(out, AX_VIRTIO_STATUS_ACKNOWLEDGE);
	set_status(out, (u8)(out->status | AX_VIRTIO_STATUS_DRIVER));
	out->num_queues = (u16)CRD(out, AX_VIRTIO_COMMON_NUMQ, 2);
	out->features_offered = read_features(out);
	return 0;
}

/* ---- PCI probe ---- */

/* [offset, offset+length) must lie inside an assigned memory BAR, without integer overflow. */
static bool cap_in_bar(const struct ax_pci_dev *pci, const struct ax_pci_virtio_cap *c)
{
	if (c->bar >= AX_PCI_NUM_BARS || c->length == 0)
		return false;
	const struct ax_pci_bar *b = &pci->bar[c->bar];
	if (b->type != AX_PCI_BAR_MEM32 && b->type != AX_PCI_BAR_MEM64)
		return false;
	if (b->base == 0)
		return false;
	return (u64)c->offset + (u64)c->length <= b->size;
}

int ax_virtio_probe(const struct ax_pci_dev *pci, const struct ax_virtio_ops *ops,
                    struct ax_virtio_dev *out)
{
	if (!pci || !out)
		return E(EINVAL);
	/* Modern ids 0x1040..0x107f; transitional ids 0x1000..0x103f only count if they carry modern caps. */
	if (pci->vendor != AX_VIRTIO_PCI_VENDOR || pci->device < 0x1000 || pci->device > 0x107f)
		return E(ENODEV);

	struct ax_pci_virtio_cap common = {0}, notify = {0}, isr = {0}, dev = {0};
	bool have_common = false, have_notify = false, have_isr = false, have_dev = false;

	u16 prev = 0, off;
	while (ax_pci_next_vendor_cap(pci, prev, &off)) {
		prev = off;   /* keep walking even if this cap is bad */
		struct ax_pci_virtio_cap c;
		if (ax_pci_virtio_cap(pci, off, &c) != 0)
			continue;
		if (!cap_in_bar(pci, &c))
			continue;
		switch (c.cfg_type) {
		case AX_VIRTIO_PCI_CAP_COMMON_CFG:
			if (!have_common && c.length >= AX_VIRTIO_COMMON_LEN) { common = c; have_common = true; }
			break;
		case AX_VIRTIO_PCI_CAP_NOTIFY_CFG:
			if (!have_notify && c.length >= NOTIFY_MIN_LEN) { notify = c; have_notify = true; }
			break;
		case AX_VIRTIO_PCI_CAP_ISR_CFG:
			if (!have_isr) { isr = c; have_isr = true; }
			break;
		case AX_VIRTIO_PCI_CAP_DEVICE_CFG:
			if (!have_dev) { dev = c; have_dev = true; }
			break;
		default:
			break;
		}
	}
	if (!have_common || !have_notify)
		return E(ENODEV);   /* required cap missing or only invalid ones (contract in virtio.h) */

	if (ax_pci_enable(pci, AX_PCI_CMD_MEM | AX_PCI_CMD_MASTER) != 0)
		return E(EIO);

	void *bars[AX_PCI_NUM_BARS] = {0};
	struct ax_virtio_regions r = {0};
#define MAP(cap, ptr)                                                      \
	do {                                                                   \
		if (!bars[(cap).bar])                                              \
			bars[(cap).bar] = ax_pci_map_bar(pci, (cap).bar);              \
		if (!bars[(cap).bar])                                              \
			return E(EIO);                                                 \
		(ptr) = (u8 *)bars[(cap).bar] + (cap).offset;                      \
	} while (0)
	MAP(common, r.common);
	MAP(notify, r.notify);
	r.notify_len = notify.length;
	r.notify_mult = notify.notify_mult;
	if (have_isr)
		MAP(isr, r.isr);
	if (have_dev) {
		MAP(dev, r.devcfg);
		r.devcfg_len = dev.length;
	}
#undef MAP

	u16 type = pci->device >= AX_VIRTIO_PCI_MODERN_BASE
	               ? (u16)(pci->device - AX_VIRTIO_PCI_MODERN_BASE)
	               : pci->subsys_device;   /* transitional id: type is in the subsystem id */
	return ax_virtio_attach(out, ops, type, &r);
}

/* ---- features ---- */

u64 ax_virtio_features(const struct ax_virtio_dev *d) { return d ? d->features_offered : 0; }
u64 ax_virtio_features_negotiated(const struct ax_virtio_dev *d) { return d ? d->features_negotiated : 0; }

void ax_virtio_set_feature_mask(struct ax_virtio_dev *d, u64 allowed)
{
	if (d)
		d->feature_mask = allowed | AX_VIRTIO_BIT(AX_VIRTIO_F_VERSION_1);
}

int ax_virtio_negotiate(struct ax_virtio_dev *d, u64 want, u64 required, u64 *negotiated)
{
	if (!d || !d->ops || !d->regs.common)
		return E(EINVAL);
	/* Only straight after attach/probe: ACKNOWLEDGE | DRIVER and nothing else. */
	if (d->status != (AX_VIRTIO_STATUS_ACKNOWLEDGE | AX_VIRTIO_STATUS_DRIVER))
		return E(EINVAL);

	const u64 v1 = AX_VIRTIO_BIT(AX_VIRTIO_F_VERSION_1);
	u64 offered = d->features_offered & (d->feature_mask | v1);
	required |= v1;
	u64 final = offered & (want | required | v1);
	if (required & ~final) {
		ax_virtio_fail(d);
		return E(ENOTSUP);
	}

	CWR(d, AX_VIRTIO_COMMON_GFSELECT, 4, 0);
	CWR(d, AX_VIRTIO_COMMON_GF, 4, (u32)final);
	CWR(d, AX_VIRTIO_COMMON_GFSELECT, 4, 1);
	CWR(d, AX_VIRTIO_COMMON_GF, 4, (u32)(final >> 32));

	set_status(d, (u8)(d->status | AX_VIRTIO_STATUS_FEATURES_OK));
	/* The device clears FEATURES_OK if it does not accept the subset (spec 3.1.1 step 6). */
	if (!(hw_status(d) & AX_VIRTIO_STATUS_FEATURES_OK)) {
		ax_virtio_fail(d);   /* FAILED, then reset */
		return E(ENODEV);
	}
	d->features_negotiated = final;
	if (negotiated)
		*negotiated = final;
	return 0;
}

/* ---- queues ---- */

static bool notify_in_range(const struct ax_virtio_dev *d, u16 notify_off)
{
	return (u64)notify_off * d->regs.notify_mult + NOTIFY_MIN_LEN <= d->regs.notify_len;
}

static int select_queue(const struct ax_virtio_dev *d, u16 index)
{
	CWR(d, AX_VIRTIO_COMMON_Q_SELECT, 2, index);
	return (u16)CRD(d, AX_VIRTIO_COMMON_Q_SELECT, 2) == index ? 0 : E(ENODEV);
}

void *ax_virtio_queue_notify_addr(const struct ax_virtio_dev *d, u16 index)
{
	if (!d || !d->ops || index >= AX_VIRTIO_MAX_QUEUES || !d->queues[index])
		return NULL;
	if (select_queue(d, index))
		return NULL;
	u16 no = (u16)CRD(d, AX_VIRTIO_COMMON_Q_NOTIFY_OFF, 2);
	if (!notify_in_range(d, no))
		return NULL;
	return (u8 *)d->regs.notify + (u32)no * d->regs.notify_mult;
}

int ax_virtio_queue_setup(struct ax_virtio_dev *d, u16 index, u16 max_size, struct ax_virtqueue **out)
{
	if (!d || !d->ops || !d->regs.common || !out)
		return E(EINVAL);
	if (index >= AX_VIRTIO_MAX_QUEUES || index >= d->num_queues)
		return E(EINVAL);
	/* After negotiate (FEATURES_OK), before start (DRIVER_OK). */
	if (!(d->status & AX_VIRTIO_STATUS_FEATURES_OK) || (d->status & AX_VIRTIO_STATUS_DRIVER_OK))
		return E(EINVAL);
	if (d->queues[index])
		return E(EBUSY);

	if (select_queue(d, index))
		return E(ENODEV);
	u16 devsize = (u16)CRD(d, AX_VIRTIO_COMMON_Q_SIZE, 2);
	if (devsize == 0)
		return E(ENODEV);   /* queue unavailable */
	if ((u16)CRD(d, AX_VIRTIO_COMMON_Q_ENABLE, 2) != 0)
		return E(EBUSY);
	u16 no = (u16)CRD(d, AX_VIRTIO_COMMON_Q_NOTIFY_OFF, 2);
	if (!notify_in_range(d, no))
		return E(EIO);

	u32 size = devsize;
	if (max_size && max_size < size)
		size = max_size;
	if (size > AX_VQ_MAX_SIZE)
		size = AX_VQ_MAX_SIZE;
	while (size & (size - 1))
		size &= size - 1;   /* round down to a power of two */
	if (size == 0)
		return E(EINVAL);

	void *naddr = (u8 *)d->regs.notify + (u32)no * d->regs.notify_mult;
	struct notify_slot *sl = slot_alloc(d, index, naddr);
	if (!sl)
		return E(ENOMEM);
	struct ax_virtqueue *vq = NULL;
	int rc = ax_vq_create(&vq, d->ops, index, (u16)size, notify_cb, sl);
	if (rc) {
		sl->owner = NULL;
		return rc;
	}
	u64 desc, avail, used;
	ax_vq_ring_phys(vq, &desc, &avail, &used);

	/* ax_vq_create may have left queue_select alone, but make sure. */
	if (select_queue(d, index)) {
		ax_vq_destroy(vq, true);   /* never enabled */
		sl->owner = NULL;
		return E(ENODEV);
	}
	CWR(d, AX_VIRTIO_COMMON_Q_SIZE, 2, size);
	CWR(d, AX_VIRTIO_COMMON_Q_MSIX, 2, AX_VIRTIO_MSI_NO_VECTOR);   /* polling: no MSI-X */
	cwr64(d, AX_VIRTIO_COMMON_Q_DESC, desc);
	cwr64(d, AX_VIRTIO_COMMON_Q_AVAIL, avail);
	cwr64(d, AX_VIRTIO_COMMON_Q_USED, used);
	CWR(d, AX_VIRTIO_COMMON_Q_ENABLE, 2, 1);
	if ((u16)CRD(d, AX_VIRTIO_COMMON_Q_ENABLE, 2) != 1) {
		CWR(d, AX_VIRTIO_COMMON_Q_ENABLE, 2, 0);
		ax_vq_destroy(vq, true);   /* never enabled, so the device cannot be using it */
		sl->owner = NULL;
		return E(EIO);
	}
	d->queues[index] = vq;
	*out = vq;
	return 0;
}

int ax_virtio_start(struct ax_virtio_dev *d)
{
	if (!d || !d->ops || !d->regs.common)
		return E(EINVAL);
	if (!(d->status & AX_VIRTIO_STATUS_FEATURES_OK) || (d->status & AX_VIRTIO_STATUS_DRIVER_OK))
		return E(EINVAL);
	set_status(d, (u8)(d->status | AX_VIRTIO_STATUS_DRIVER_OK));
	u8 hs = hw_status(d);
	if (hs & (AX_VIRTIO_STATUS_DEVICE_NEEDS_RESET | AX_VIRTIO_STATUS_FAILED)) {
		ax_virtio_fail(d);
		return E(EIO);
	}
	return 0;
}

/* ---- device-specific config ---- */

u32 ax_virtio_cfg_len(const struct ax_virtio_dev *d)
{
	return (d && d->regs.devcfg) ? d->regs.devcfg_len : 0;
}

static int cfg_check(const struct ax_virtio_dev *d, u32 off, u8 width)
{
	if (!d || !d->ops || !d->regs.devcfg)
		return E(EINVAL);
	if (width != 1 && width != 2 && width != 4 && width != 8)
		return E(EINVAL);
	if (off % width)
		return E(EINVAL);
	if ((u64)off + width > d->regs.devcfg_len)
		return E(EINVAL);
	return 0;
}

int ax_virtio_cfg_read(const struct ax_virtio_dev *d, u32 off, u8 width, u64 *out)
{
	int rc = cfg_check(d, off, width);
	if (rc)
		return rc;
	if (!out)
		return E(EINVAL);
	for (int i = 0; i < CFG_GEN_TRIES; i++) {
		u8 gen = (u8)CRD(d, AX_VIRTIO_COMMON_CFGGEN, 1);
		u64 v;
		if (width == 8)   /* two 32-bit halves, low first */
			v = (u32)rd(d, d->regs.devcfg, off, 4) | ((u64)(u32)rd(d, d->regs.devcfg, off + 4, 4) << 32);
		else
			v = rd(d, d->regs.devcfg, off, width);
		if ((u8)CRD(d, AX_VIRTIO_COMMON_CFGGEN, 1) == gen) {
			*out = v;
			return 0;
		}
	}
	return E(EIO);   /* never settled */
}

int ax_virtio_cfg_write(const struct ax_virtio_dev *d, u32 off, u8 width, u64 val)
{
	int rc = cfg_check(d, off, width);
	if (rc)
		return rc;
	if (width == 8) {
		wr(d, d->regs.devcfg, off, 4, (u32)val);
		wr(d, d->regs.devcfg, off + 4, 4, (u32)(val >> 32));
	} else {
		wr(d, d->regs.devcfg, off, width, val);
	}
	return 0;
}
