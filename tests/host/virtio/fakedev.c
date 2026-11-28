/* SPDX-License-Identifier: MIT */
/* MOCK: see fakedev.h. Not hardware. Owner: L11-W05 (T032). */
#include <string.h>
#include "fakedev.h"

void fd_init(struct fakedev *d, uint64_t offered, uint16_t numq)
{
	memset(d, 0, sizeof(*d));
	d->offered = offered;
	d->numq = numq > FD_MAXQ ? FD_MAXQ : numq;
}

void fd_set_queue(struct fakedev *d, int idx, uint16_t size, uint16_t notify_off)
{
	if (idx < 0 || idx >= FD_MAXQ)
		return;
	d->q[idx].size = size;
	d->q[idx].notify_off = notify_off;
}

static struct fd_queue *selq(struct fakedev *d)
{
	return d->qsel < d->numq && d->qsel < FD_MAXQ ? &d->q[d->qsel] : 0;
}

/* queue_desc/driver/device are 64-bit but a driver may access them as two 4-byte halves, low first
 * (virtio 1.x 4.1.3). Returns the field base offset if off is inside one, else 0. */
static uint32_t q64_base(uint32_t off)
{
	if (off >= FD_QDESC && off < FD_QDESC + 8) return FD_QDESC;
	if (off >= FD_QDRIVER && off < FD_QDRIVER + 8) return FD_QDRIVER;
	if (off >= FD_QDEVICE && off < FD_QDEVICE + 8) return FD_QDEVICE;
	return 0;
}
static uint64_t *q64_ptr(struct fd_queue *q, uint32_t base)
{
	return base == FD_QDESC ? &q->desc : base == FD_QDRIVER ? &q->driver : &q->device;
}

static uint64_t common_read(struct fakedev *d, uint32_t off, int w)
{
	struct fd_queue *q = selq(d);
	uint32_t b64 = q64_base(off);
	if (b64 && (w == 4 && (off & 3) == 0)) {          /* half access */
		uint64_t v = q ? *q64_ptr(q, b64) : 0;
		return off == b64 ? (uint32_t)v : (uint32_t)(v >> 32);
	}
	switch (off) {
	case FD_DFSEL:   return w == 4 ? d->dfsel : (d->bad_access++, ~0ull);
	case FD_DF:
		if (w != 4) { d->bad_access++; return ~0ull; }
		return d->dfsel == 0 ? (uint32_t)d->offered : d->dfsel == 1 ? (uint32_t)(d->offered >> 32) : 0;
	case FD_GFSEL:   return w == 4 ? d->gfsel : (d->bad_access++, ~0ull);
	case FD_GF:
		if (w != 4) { d->bad_access++; return ~0ull; }
		return d->gfsel == 0 ? (uint32_t)d->driver_feat : d->gfsel == 1 ? (uint32_t)(d->driver_feat >> 32) : 0;
	case FD_NUMQ:    return w == 2 ? d->numq : (d->bad_access++, ~0ull);
	case FD_STATUS:  return w == 1 ? d->status : (d->bad_access++, ~0ull);
	case FD_CFGGEN:  return w == 1 ? d->cfg_gen : (d->bad_access++, ~0ull);
	case FD_QSEL:    return w == 2 ? d->qsel : (d->bad_access++, ~0ull);
	case FD_QSIZE:   return w == 2 ? (q ? q->size : 0) : (d->bad_access++, ~0ull);
	case FD_QENABLE: return w == 2 ? (q ? q->enable : 0) : (d->bad_access++, ~0ull);
	case FD_QNOFF:   return w == 2 ? (q ? q->notify_off : 0) : (d->bad_access++, ~0ull);
	case FD_QDESC:   return w == 8 ? (q ? q->desc : 0) : (d->bad_access++, ~0ull);
	case FD_QDRIVER: return w == 8 ? (q ? q->driver : 0) : (d->bad_access++, ~0ull);
	case FD_QDEVICE: return w == 8 ? (q ? q->device : 0) : (d->bad_access++, ~0ull);
	case FD_MSIX: case FD_QMSIX: return 0xffff; /* NO_VECTOR */
	default: d->bad_access++; return ~0ull;
	}
}

static void reset(struct fakedev *d)
{
	int i;
	d->status = 0;
	d->driver_feat = 0;
	d->dfsel = d->gfsel = 0;
	for (i = 0; i < FD_MAXQ; i++) {
		d->q[i].enable = 0;
		d->q[i].desc = d->q[i].driver = d->q[i].device = 0;
	}
}

static void status_write(struct fakedev *d, uint8_t v)
{
	if (d->status_log_n < FD_MAX_STATUS_LOG) {
		d->status_seq[d->status_log_n] = ++d->seq;
		d->status_log[d->status_log_n++] = v;
	}
	if (d->knob_ignore_status_ack)
		return;
	if (v == 0) {
		if (!d->knob_reset_never_acks)
			reset(d);
		return;
	}
	if ((v & FD_ST_FEATOK) && d->knob_no_features_ok)
		v = (uint8_t)(v & ~FD_ST_FEATOK);
	d->status = v;
}

static void common_write(struct fakedev *d, uint32_t off, int w, uint64_t val)
{
	struct fd_queue *q = selq(d);
	uint32_t b64 = q64_base(off);
	if (b64 && w == 4 && (off & 3) == 0) {            /* half access, low then high */
		if (q) {
			uint64_t *p = q64_ptr(q, b64);
			if (off == b64) *p = (*p & ~0xffffffffull) | (uint32_t)val;
			else *p = (*p & 0xffffffffull) | ((uint64_t)(uint32_t)val << 32);
		}
		return;
	}
	switch (off) {
	case FD_DFSEL: if (w == 4) d->dfsel = (uint32_t)val; else d->bad_access++; break;
	case FD_GFSEL: if (w == 4) d->gfsel = (uint32_t)val; else d->bad_access++; break;
	case FD_GF:
		if (w != 4) { d->bad_access++; break; }
		if (d->gfsel == 0) d->driver_feat = (d->driver_feat & ~0xffffffffull) | (uint32_t)val;
		else if (d->gfsel == 1) d->driver_feat = (d->driver_feat & 0xffffffffull) | ((uint64_t)(uint32_t)val << 32);
		break;
	case FD_STATUS: if (w == 1) status_write(d, (uint8_t)val); else d->bad_access++; break;
	case FD_QSEL:   if (w == 2) d->qsel = (uint16_t)val; else d->bad_access++; break;
	case FD_QSIZE:  if (w == 2) { if (q && val <= q->size) q->size = (uint16_t)val; } else d->bad_access++; break;
	case FD_QENABLE: if (w == 2) { if (q) { q->enable = (uint16_t)val; if (val) q->enable_seq = ++d->seq; } } else d->bad_access++; break;
	case FD_QDESC:   if (w == 8) { if (q) q->desc = val; } else d->bad_access++; break;
	case FD_QDRIVER: if (w == 8) { if (q) q->driver = val; } else d->bad_access++; break;
	case FD_QDEVICE: if (w == 8) { if (q) q->device = val; } else d->bad_access++; break;
	case FD_MSIX: case FD_QMSIX: break;
	default: d->bad_access++; break;  /* read-only or unmodelled register */
	}
}

uint64_t fd_read(struct fakedev *d, int region, uint32_t off, int width)
{
	uint64_t v = 0;
	d->reads++;
	if (width != 1 && width != 2 && width != 4 && width != 8) { d->bad_access++; return ~0ull; }
	switch (region) {
	case FD_REG_COMMON: return common_read(d, off, width);
	case FD_REG_ISR:
		if (off != 0 || width != 1) { d->bad_access++; return ~0ull; }
		v = d->isr; d->isr = 0; return v;   /* read clears */
	case FD_REG_DEVICE:
		if (off + (uint32_t)width > FD_DEVCFG_LEN) { d->bad_access++; return ~0ull; }
		memcpy(&v, &d->devcfg[off], (size_t)width);
		if (d->knob_cfg_changes) d->cfg_gen++;
		return v;
	case FD_REG_NOTIFY: return 0;
	default: d->bad_access++; return ~0ull;
	}
}

void fd_write(struct fakedev *d, int region, uint32_t off, int width, uint64_t val)
{
	d->writes++;
	if (width != 1 && width != 2 && width != 4 && width != 8) { d->bad_access++; return; }
	switch (region) {
	case FD_REG_COMMON: common_write(d, off, width, val); break;
	case FD_REG_NOTIFY:
		if (d->notify_log_n < 16) {
			d->notify_log[d->notify_log_n].off = off;
			d->notify_log[d->notify_log_n].val = (uint32_t)val;
			d->notify_log_n++;
		}
		break;
	case FD_REG_DEVICE:
		if (off + (uint32_t)width > FD_DEVCFG_LEN) { d->bad_access++; break; }
		memcpy(&d->devcfg[off], &val, (size_t)width);
		break;
	default: d->bad_access++; break;
	}
}
