/* SPDX-License-Identifier: MIT */
#include <stdarg.h>
#include <string.h>
#include <stdbool.h>
#include <ax/virtio.h>
#include <ax/delay.h>
#include <ax/printk.h>
#include <ax/pci.h>
#include <ax/pmm.h>
#include <ax/dma.h>
#include "mock_virtio.h"
#include "fake_phys.h"
#ifdef MOCK_RING
#include "virtqueue.h"
#include "fake_vdev.h"
#include <stdint.h>
#endif

#define QMAX 64
#ifdef MOCK_RING
/* REAL virtqueue.c rings; the device side is W04's fake_vdev. Transport (ax_virtio_*) is still mocked. */
const int mock_is_ring = 1;
static struct ax_virtqueue *rq[2];
static struct fvd fvd[2];
static unsigned kick_n[2];
static void on_notify(void *ctx, u16 qi) { (void)qi; fvd_notify(ctx); }
static void *ops_dma_alloc(void *c, usize n, usize al, u64 *ph) { (void)c; uint64_t p = 0; void *r = ax_dma_alloc_flags(n, al, AX_DMA_32BIT, &p); if (ph) *ph = p; return r; }
static void ops_dma_free(void *c, void *p, usize n) { (void)c; ax_dma_free(p, n); }
static void ops_barrier(void *c, int k) { (void)c; (void)k; __atomic_thread_fence(__ATOMIC_SEQ_CST); }
static const struct ax_virtio_ops rops = { .dma_alloc = ops_dma_alloc, .dma_free = ops_dma_free, .barrier = ops_barrier };
#define MV_COOKIE_TAG 0xFEED0000u
#else
const int mock_is_ring = 0;
struct ax_virtqueue {
	unsigned index, depth;
	struct mv_chain add[QMAX * 4];  unsigned add_n, taken_n;       /* chains in add order */
	struct { void *cookie; uint32_t len; } used[QMAX * 4]; unsigned used_n, used_got;
	unsigned kicks; int poisoned;
};
static struct ax_virtqueue vq[2];
#endif
static int vget_err[2], vadd_err[2];
static struct { uint64_t feat; uint8_t mac[6]; int link; int fprobe, fneg, fstart, freset, fq[2]; uint64_t neg; unsigned frees; unsigned depth; int autoc; unsigned resets, starts, polls; uint32_t last_to; } m;
static uint8_t last_tx[4096]; static size_t last_tx_n;

void mock_reset(void)
{
	
#ifdef MOCK_RING
	for (int i = 0; i < 2; i++) { ax_vq_destroy(rq[i], true); rq[i] = NULL; kick_n[i] = 0; }
	memset(fvd, 0, sizeof fvd);
#else
	memset(vq, 0, sizeof vq);
#endif
	memset(&m, 0, sizeof m); memset(vget_err, 0, sizeof vget_err); memset(vadd_err, 0, sizeof vadd_err);
	m.feat = AX_VIRTIO_BIT(AX_VIRTIO_F_VERSION_1) | (1ull << 5) | (1ull << 16);   /* VERSION_1, MAC, STATUS */
	static const uint8_t mac[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
	memcpy(m.mac, mac, 6); m.link = 1; m.depth = 32; m.autoc = 1; last_tx_n = 0;
}
void mock_set_features(uint64_t f) { m.feat = f; }
void mock_set_mac(const uint8_t mac[6]) { memcpy(m.mac, mac, 6); }
void mock_set_link(int up) { m.link = up; }
void mock_fail_probe(int e) { m.fprobe = e; }
void mock_fail_negotiate(int e) { m.fneg = e; }
void mock_fail_queue_setup(unsigned i, int e) { if (i < 2) m.fq[i] = e; }
void mock_fail_start(int e) { m.fstart = e; }
void mock_fail_reset(int e) { m.freset = e; }
void mock_queue_depth(unsigned d) { m.depth = d > QMAX ? QMAX : d; }
void mock_tx_autocomplete(int on) { m.autoc = on; }

/* ---- ax_virtio_* (API v0.2 of ax/virtio.h) ---- */
#ifdef MOCK_RING
/* Over the real ring a layer error is produced by a device lie: err 71 (EPROTO) pushes an unknown used id. */
void mock_fail_vq_get(unsigned q, int err) { if (q < 2 && err == 71) mock_push_raw(q, NULL, 0); }
#else
void mock_fail_vq_get(unsigned q, int err) { if (q < 2) vget_err[q] = err; }
#endif
void mock_fail_vq_add(unsigned q, int err) { if (q < 2) vadd_err[q] = err; }
int ax_virtio_probe(const struct ax_pci_dev *pci, const struct ax_virtio_ops *ops, struct ax_virtio_dev *out)
{ (void)pci; (void)ops; (void)out; return m.fprobe ? -m.fprobe : 0; }
u64 ax_virtio_features(const struct ax_virtio_dev *d) { (void)d; return m.feat; }
u64 ax_virtio_features_negotiated(const struct ax_virtio_dev *d) { (void)d; return m.neg; }
void ax_virtio_set_feature_mask(struct ax_virtio_dev *d, u64 allowed) { (void)d; (void)allowed; }
int ax_virtio_negotiate(struct ax_virtio_dev *d, u64 want, u64 required, u64 *negotiated)
{
	(void)d;
	if (m.fneg) return -m.fneg;
	u64 fin = m.feat & (want | AX_VIRTIO_BIT(AX_VIRTIO_F_VERSION_1));
	if ((fin & required) != required || !(fin & AX_VIRTIO_BIT(AX_VIRTIO_F_VERSION_1))) return -95;   /* -ENOTSUP */
	m.neg = fin; if (negotiated) *negotiated = fin;
	return 0;
}
int ax_virtio_queue_setup(struct ax_virtio_dev *d, u16 index, u16 max_size, struct ax_virtqueue **q)
{
	(void)d; (void)max_size;
	if (index > 1) return -22;
	if (m.fq[index]) return -m.fq[index];
#ifdef MOCK_RING
	u16 sz = 1; while ((unsigned)sz * 2 <= m.depth) sz = (u16)(sz * 2);
	if (ax_vq_create(&rq[index], &rops, index, sz, on_notify, &fvd[index]) != 0) return -12;
	u64 dp, ap, up; ax_vq_ring_phys(rq[index], &dp, &ap, &up);
	fvd_attach(&fvd[index], sz, dp, ap, up);
	*q = rq[index];
#else
	vq[index].index = index; vq[index].depth = m.depth; *q = &vq[index];
#endif
	return 0;
}
void *ax_virtio_queue_notify_addr(const struct ax_virtio_dev *d, u16 i) { (void)d; (void)i; return NULL; }
int ax_virtio_start(struct ax_virtio_dev *d) { (void)d; if (m.fstart) return -m.fstart; m.starts++; return 0; }
int ax_virtio_fail(struct ax_virtio_dev *d) { return ax_virtio_reset(d); }
int ax_virtio_reset(struct ax_virtio_dev *d) { (void)d; m.resets++; return m.freset ? -m.freset : 0; }
int ax_virtio_free(struct ax_virtio_dev *d)
{
	(void)d; m.frees++;
#ifdef MOCK_RING
	if (m.freset) return -16;                 /* -EBUSY: unconfirmed reset, rings leaked on purpose */
	for (int i = 0; i < 2; i++) { ax_vq_destroy(rq[i], true); rq[i] = NULL; }
#endif
	return 0;
}
int ax_virtio_cfg_read(const struct ax_virtio_dev *d, u32 off, u8 width, u64 *out)
{
	(void)d;
	if (off < 6 && width == 1) { *out = m.mac[off]; return 0; }
	if (off == 6 && width == 2) { *out = m.link ? 1 : 0; return 0; }
	return -22;
}
int ax_virtio_cfg_write(const struct ax_virtio_dev *d, u32 off, u8 w, u64 v) { (void)d; (void)off; (void)w; (void)v; return -22; }
u32 ax_virtio_cfg_len(const struct ax_virtio_dev *d) { (void)d; return 8; }
u64 ax_virtio_now_us(const struct ax_virtio_dev *d) { (void)d; return 0; }
void ax_virtio_delay_us(const struct ax_virtio_dev *d, u32 us) { (void)d; (void)us; }
const struct ax_virtio_ops *ax_virtio_default_ops(void) { return NULL; }

#ifndef MOCK_RING
/* ---- ax_vq_* ---- */
unsigned mock_outstanding(unsigned q)
{
	unsigned held = 0;
	for (unsigned i = vq[q].used_got; i < vq[q].add_n; i++) held += vq[q].add[i].nbuf;
	return held;
}
int ax_vq_add(struct ax_virtqueue *q, const struct ax_vq_buf *bufs, unsigned n, void *cookie)
{
	if (!q || !bufs || !n || n > MV_MAXBUF || !cookie) return -22;
	if (vadd_err[q->index]) return -vadd_err[q->index];
	if (q->poisoned) return -5;                                          /* -EIO */
	if (n > ax_vq_free_descs(q) || q->add_n >= QMAX * 4) return -28;   /* -ENOSPC */
	struct mv_chain *c = &q->add[q->add_n++];
	c->nbuf = n; c->cookie = cookie;
	for (unsigned i = 0; i < n; i++) { c->buf[i].phys = bufs[i].phys; c->buf[i].len = bufs[i].len; c->buf[i].device_writes = bufs[i].device_writes; }
	return 0;
}
void ax_vq_kick(struct ax_virtqueue *q) { q->kicks++; }
int ax_vq_get(struct ax_virtqueue *q, void **cookie, u32 *written_len)
{
	if (q->poisoned) return -5;                                          /* poisoned: -EIO from now on */
	if (vget_err[q->index]) { if (vget_err[q->index] == 71) q->poisoned = 1; return -vget_err[q->index]; }
	if (q->used_got >= q->used_n) return -11;                            /* -EAGAIN */
	if (written_len) *written_len = q->used[q->used_got].len;
	*cookie = q->used[q->used_got++].cookie;
	return 0;
}
bool ax_vq_poisoned(const struct ax_virtqueue *q) { return q->poisoned; }
unsigned ax_vq_free_descs(const struct ax_virtqueue *q)
{
	unsigned held = 0;
	for (unsigned i = q->used_got; i < q->add_n; i++) held += q->add[i].nbuf;
	return held >= q->depth ? 0 : q->depth - held;
}
u16 ax_vq_size(const struct ax_virtqueue *q) { return (u16)q->depth; }
unsigned ax_vq_index(const struct ax_virtqueue *q) { return q->index; }
int ax_vq_set_callback(struct ax_virtqueue *q, void (*cb)(struct ax_virtqueue *, void *), void *arg) { (void)q; (void)cb; (void)arg; return -95; }

#endif /* !MOCK_RING */

#ifdef MOCK_RING
unsigned mock_outstanding(unsigned q) { return rq[q] ? (unsigned)ax_vq_size(rq[q]) - ax_vq_free_descs(rq[q]) : 0; }
/* ---- device side over fake_vdev ---- */
unsigned mock_pending(unsigned q) { return fvd[q].qsize ? fvd_pending(&fvd[q]) : 0; }
int mock_take(unsigned q, struct mv_chain *out)
{
	struct fvd_req r;
	if (!fvd[q].qsize || fvd_take(&fvd[q], &r)) return -1;
	memset(out, 0, sizeof *out);
	out->nbuf = r.ndesc > MV_MAXBUF ? MV_MAXBUF : r.ndesc;
	for (unsigned i = 0; i < out->nbuf; i++) {
		out->buf[i].phys = r.addr[i]; out->buf[i].len = r.len[i]; out->buf[i].device_writes = !!(r.flags[i] & 2);
	}
	out->cookie = (void *)(uintptr_t)(MV_COOKIE_TAG | r.head);
	return 0;
}
int mock_push_raw(unsigned q, void *cookie, uint32_t len)
{
	uintptr_t c = (uintptr_t)cookie;
	uint32_t id = (c & 0xFFFF0000u) == MV_COOKIE_TAG ? (uint32_t)(c & 0xFFFFu) : 0x7FFFu;   /* bogus id */
	if (!fvd[q].qsize) return -1;
	fvd_push_raw(&fvd[q], id, len);
	return 0;
}
int mock_complete(unsigned q, const struct mv_chain *c, uint32_t len) { return mock_push_raw(q, c->cookie, len); }
void *mock_buf(const struct mv_chain *c, unsigned i) { return ax_phys_to_virt(c->buf[i].phys); }
int mock_deliver_rx(const void *frame, size_t len, uint32_t claimed)
{
	struct mv_chain c;
	if (mock_take(0, &c)) return -1;
	uint8_t *b = mock_buf(&c, 0);
	memset(b, 0, 12);
	if (12 + len <= c.buf[0].len) memcpy(b + 12, frame, len);
	return mock_complete(0, &c, claimed ? claimed : (uint32_t)(12 + len));
}
size_t mock_last_tx(uint8_t *dst, size_t cap)
{ size_t n = last_tx_n < cap ? last_tx_n : cap; memcpy(dst, last_tx, n); return n; }
unsigned mock_kicks(unsigned q) { return fvd[q].notifies; }
#else
/* ---- device side ---- */
unsigned mock_pending(unsigned q) { return vq[q].add_n - vq[q].taken_n; }
int mock_take(unsigned q, struct mv_chain *out)
{ if (vq[q].taken_n >= vq[q].add_n) return -1; *out = vq[q].add[vq[q].taken_n++]; return 0; }
int mock_complete(unsigned q, const struct mv_chain *c, uint32_t len) { return mock_push_raw(q, c->cookie, len); }
int mock_push_raw(unsigned q, void *cookie, uint32_t len)
{
	if (vq[q].used_n >= QMAX * 4) return -1;
	vq[q].used[vq[q].used_n].cookie = cookie; vq[q].used[vq[q].used_n].len = len; vq[q].used_n++;
	return 0;
}
void *mock_buf(const struct mv_chain *c, unsigned i) { return ax_phys_to_virt(c->buf[i].phys); }
int mock_deliver_rx(const void *frame, size_t len, uint32_t claimed)
{
	struct mv_chain c;
	if (mock_take(0, &c)) return -1;
	uint8_t *b = mock_buf(&c, 0);
	memset(b, 0, 12);
	if (12 + len <= c.buf[0].len) memcpy(b + 12, frame, len);   /* never write past the driver's buffer */
	return mock_complete(0, &c, claimed ? claimed : (uint32_t)(12 + len));
}
size_t mock_last_tx(uint8_t *dst, size_t cap)
{ size_t n = last_tx_n < cap ? last_tx_n : cap; memcpy(dst, last_tx, n); return n; }
unsigned mock_kicks(unsigned q) { return vq[q].kicks; }
#endif
unsigned mock_resets(void) { return m.resets; }
unsigned mock_frees(void) { return m.frees; }
unsigned mock_starts(void) { return m.starts; }
unsigned mock_polls(void) { return m.polls; }
uint32_t mock_last_timeout_us(void) { return m.last_to; }

/* tx: service pending tx chains (record bytes, complete) */
static void service_tx(void)
{
	struct mv_chain c;
	while (mock_take(1, &c) == 0) {
		last_tx_n = 0;
		for (unsigned i = 0; i < c.nbuf; i++) {
			uint32_t l = c.buf[i].len;
			if (last_tx_n + l <= sizeof last_tx) { memcpy(last_tx + last_tx_n, mock_buf(&c, i), l); last_tx_n += l; }
		}
		mock_complete(1, &c, 0);
	}
}

/* ---- ax/delay.h and printk, replaced for host tests ---- */
bool ax_poll_until_us(bool (*cond)(void *), void *arg, uint32_t timeout_us)
{
	m.polls++; m.last_to = timeout_us;
	for (int i = 0; i < 4; i++) {          /* bounded: a stalled device times out without sleeping */
		if (cond(arg)) return true;
		if (m.autoc) service_tx();
	}
	return cond(arg);
}
void ax_udelay(uint32_t us) { (void)us; }
void ax_mdelay(uint32_t ms) { (void)ms; }
uint64_t ax_clock_us(void) { return 0; }
void printk(const char *fmt, ...) { (void)fmt; }
