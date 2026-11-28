/* SPDX-License-Identifier: MIT */
/* MOCK: fake PCI bus model. See fakebus.h. Not hardware. Owner: L01-W08. */
#include "fakebus.h"

#include "../xhci/nodump.h"
#include <stdlib.h>
#include <string.h>

/* config space offsets */
#define R_CMD 0x04
#define R_STATUS 0x06
#define R_HDR 0x0E
#define R_BAR0 0x10
#define R_CAPPTR 0x34
#define R_IRQ 0x3C

static uint32_t ones(int w) { return w == 1 ? 0xFFu : w == 2 ? 0xFFFFu : 0xFFFFFFFFu; }

static void put(struct fb_dev *d, unsigned off, int w, uint32_t v)
{
	for (int i = 0; i < w; i++)
		d->cfg[off + i] = (uint8_t)(v >> (8 * i));
}

static uint32_t get(const struct fb_dev *d, unsigned off, int w)
{
	uint32_t v = 0;
	for (int i = 0; i < w; i++)
		v |= (uint32_t)d->cfg[off + i] << (8 * i);
	return v;
}

static void wmask(struct fb_dev *d, unsigned off, unsigned len, uint8_t m)
{
	for (unsigned i = 0; i < len && off + i < FB_CFG_SIZE; i++)
		d->wm[off + i] = m;
}

struct fakebus *fb_new(void)
{
	struct fakebus *fb = calloc(1, sizeof(*fb));
	if (!fb)
		return NULL;
	fb->enforce_routing = 1;
	fb->ecam_view.fb = fb;
	fb->ecam_view.legacy = 0;
	fb->legacy_view.fb = fb;
	fb->legacy_view.legacy = 1;
	return fb;
}

void fb_free(struct fakebus *fb)
{
	if (!fb)
		return;
	for (int i = 0; i < fb->ndev; i++)
		free(fb->dev[i]);
	free(fb);
}

void fb_stats_reset(struct fakebus *fb)
{
	fb->reads = fb->writes = fb->absent_reads = fb->bad_access = fb->unrouted = fb->w1c_cleared = 0;
	memset(fb->reads_w, 0, sizeof(fb->reads_w));
	memset(fb->writes_w, 0, sizeof(fb->writes_w));
	fb->log_n = 0;
}

void fb_set_routing(struct fakebus *fb, int enforce) { fb->enforce_routing = enforce; }

struct fb_dev *fb_find(struct fakebus *fb, u16 seg, u8 bus, u8 dev, u8 fn)
{
	for (int i = 0; i < fb->ndev; i++) {
		struct fb_dev *d = fb->dev[i];
		if (d->addr.seg == seg && d->addr.bus == bus && d->addr.dev == dev && d->addr.fn == fn)
			return d;
	}
	return NULL;
}

void fb_remove(struct fakebus *fb, struct fb_dev *d)
{
	for (int i = 0; i < fb->ndev; i++) {
		if (fb->dev[i] == d) {
			free(d);
			fb->dev[i] = fb->dev[--fb->ndev];
			return;
		}
	}
}

struct fb_dev *fb_add_dev(struct fakebus *fb, u16 seg, u8 bus, u8 dev, u8 fn,
			  u16 vendor, u16 device, u32 class_code, u8 revision)
{
	if (dev > 31 || fn > 7 || fb->ndev >= FB_MAX_DEVS || fb_find(fb, seg, bus, dev, fn))
		return NULL;
	struct fb_dev *d = calloc(1, sizeof(*d));
	if (!d)
		return NULL;
	d->addr.seg = seg; d->addr.bus = bus; d->addr.dev = dev; d->addr.fn = fn;
	put(d, 0x00, 2, vendor);
	put(d, 0x02, 2, device);
	d->cfg[0x08] = revision;
	d->cfg[0x09] = (uint8_t)class_code;
	d->cfg[0x0A] = (uint8_t)(class_code >> 8);
	d->cfg[0x0B] = (uint8_t)(class_code >> 16);
	d->cfg[R_IRQ + 1] = 0;
	/* Command: io, mem, bus master, parity err resp (bits 0-2, 6), SERR (8), INTx disable (10) */
	d->wm[R_CMD] = 0x47; d->wm[R_CMD + 1] = 0x05;
	/* Status: bits 8, 11-15 are write-1-to-clear; the rest is read-only */
	d->w1c[R_STATUS] = 0x00; d->w1c[R_STATUS + 1] = 0xF9;
	d->wm[0x0C] = 0xFF;         /* cache line size */
	d->wm[R_IRQ] = 0xFF;        /* interrupt line */
	d->next_cap_off = 0x40;
	d->next_ext_off = 0x100;
	fb->dev[fb->ndev++] = d;
	return d;
}

struct fb_dev *fb_add_bridge(struct fakebus *fb, u16 seg, u8 bus, u8 dev, u8 fn,
			     u16 vendor, u16 device, u8 secondary, u8 subordinate, int preconfigured)
{
	struct fb_dev *d = fb_add_dev(fb, seg, bus, dev, fn, vendor, device, 0x060400, 0);
	if (!d)
		return NULL;
	d->is_bridge = 1;
	d->cfg[R_HDR] = 0x01;
	wmask(d, 0x18, 4, 0xFF);            /* primary, secondary, subordinate, secondary latency */
	wmask(d, 0x1C, 2, 0xF0);            /* io base/limit */
	d->w1c[0x1E] = 0x00; d->w1c[0x1F] = 0xF9;   /* secondary status */
	/* mem base/limit and prefetch base/limit: low byte of each u16 has 4 ro bits, high byte is rw */
	d->wm[0x20] = 0xF0; d->wm[0x21] = 0xFF; d->wm[0x22] = 0xF0; d->wm[0x23] = 0xFF;
	d->wm[0x24] = 0xF0; d->wm[0x25] = 0xFF; d->wm[0x26] = 0xF0; d->wm[0x27] = 0xFF;
	wmask(d, 0x28, 8, 0xFF);            /* pref upper 32 bits */
	wmask(d, 0x30, 4, 0xFF);            /* io upper 16 bits */
	wmask(d, 0x3E, 2, 0xFF);            /* bridge control */
	if (preconfigured) {
		d->cfg[0x18] = bus;
		d->cfg[0x19] = secondary;
		d->cfg[0x1A] = subordinate;
	}
	return d;
}

struct fb_dev *fb_add_host_bridge(struct fakebus *fb, u16 seg, u8 bus, u8 dev, u8 fn, u16 vendor, u16 device)
{
	return fb_add_dev(fb, seg, bus, dev, fn, vendor, device, 0x060000, 0);
}

void fb_set_multifunction(struct fb_dev *d) { d->cfg[R_HDR] |= 0x80; }
void fb_set_pcie(struct fb_dev *d) { d->pcie = 1; }

void fb_set_subsys(struct fb_dev *d, u16 sv, u16 sd)
{
	if (d->is_bridge)
		return;
	put(d, 0x2C, 2, sv);
	put(d, 0x2E, 2, sd);
}

void fb_set_irq(struct fb_dev *d, u8 line, u8 pin)
{
	d->cfg[R_IRQ] = line;
	d->cfg[R_IRQ + 1] = pin;
}

int fb_set_bar(struct fb_dev *d, int idx, int kind, u64 size, int pref)
{
	int nbars = d->is_bridge ? 2 : 6;
	unsigned off = R_BAR0 + 4 * idx;
	if (idx < 0 || idx >= nbars)
		return -1;
	if (kind == FB_BAR_MEM64 && idx + 1 >= nbars)
		return -1;
	if (size == 0) {
		put(d, off, 4, 0);
		wmask(d, off, 4, 0);
		if (kind == FB_BAR_MEM64) { put(d, off + 4, 4, 0); wmask(d, off + 4, 4, 0); }
		return 0;
	}
	if (size & (size - 1))
		return -1;
	if (kind == FB_BAR_IO) {
		if (size < 4 || size > 0x100) return -1;
		uint32_t m = (uint32_t)(~(size - 1)) & 0xFFFFFFFCu;
		put(d, off, 4, 1);
		for (int i = 0; i < 4; i++) d->wm[off + i] = (uint8_t)(m >> (8 * i));
		return 0;
	}
	if (size < 16)
		return -1;
	uint32_t flags = (pref ? 8u : 0u) | (kind == FB_BAR_MEM64 ? 4u : 0u);
	if (kind == FB_BAR_MEM32) {
		if (size > 0x80000000ull) return -1;
		uint32_t m = (uint32_t)(~(size - 1)) & 0xFFFFFFF0u;
		put(d, off, 4, flags);
		for (int i = 0; i < 4; i++) d->wm[off + i] = (uint8_t)(m >> (8 * i));
		return 0;
	}
	if (kind != FB_BAR_MEM64)
		return -1;
	u64 m = ~(size - 1);
	uint32_t lo = (uint32_t)m & 0xFFFFFFF0u, hi = (uint32_t)(m >> 32);
	put(d, off, 4, flags);
	put(d, off + 4, 4, 0);
	for (int i = 0; i < 4; i++) {
		d->wm[off + i] = (uint8_t)(lo >> (8 * i));
		d->wm[off + 4 + i] = (uint8_t)(hi >> (8 * i));
	}
	return 0;
}

int fb_preassign_bar(struct fb_dev *d, int idx, u64 addr)
{
	unsigned off = R_BAR0 + 4 * idx;
	if (idx < 0 || idx >= (d->is_bridge ? 2 : 6))
		return -1;
	/* mask from write-mask: bytes of wm at off form the writable-bit mask */
	uint32_t wlo = (uint32_t)d->wm[off] | (uint32_t)d->wm[off + 1] << 8 |
		       (uint32_t)d->wm[off + 2] << 16 | (uint32_t)d->wm[off + 3] << 24;
	uint32_t flags = d->cfg[off] & 0xF;
	if (flags & 1) {                       /* IO */
		put(d, off, 4, ((uint32_t)addr & wlo) | flags);
		return 0;
	}
	put(d, off, 4, ((uint32_t)addr & wlo) | flags);
	if (((flags >> 1) & 3) == 2) {         /* MEM64 */
		uint32_t whi = (uint32_t)d->wm[off + 4] | (uint32_t)d->wm[off + 5] << 8 |
			       (uint32_t)d->wm[off + 6] << 16 | (uint32_t)d->wm[off + 7] << 24;
		put(d, off + 4, 4, (uint32_t)(addr >> 32) & whi);
	}
	return 0;
}

/* ---- capabilities ------------------------------------------------------------------------- */
int fb_add_cap(struct fb_dev *d, u8 id, u8 len)
{
	unsigned off = (d->next_cap_off + 3u) & ~3u;
	if (len < 2 || off + len > 256)
		return -1;
	d->cfg[off] = id;
	d->cfg[off + 1] = 0;
	if (d->last_cap)
		d->cfg[d->last_cap + 1] = (uint8_t)off;
	else
		d->cfg[R_CAPPTR] = (uint8_t)off;
	d->last_cap = (uint8_t)off;
	d->cfg[R_STATUS] |= 0x10;               /* capabilities list present */
	d->next_cap_off = (uint8_t)((off + len + 3) & ~3u);
	if (off + len + 3 >= 256)
		d->next_cap_off = 0xFC;         /* exhausted: next add fails */
	return (int)off;
}

int fb_add_ext_cap(struct fb_dev *d, u16 id, u8 version, u16 len)
{
	unsigned off = (d->next_ext_off + 3u) & ~3u;
	if (len < 4 || off + len > FB_CFG_SIZE)
		return -1;
	put(d, off, 4, (uint32_t)id | ((uint32_t)(version & 0xF) << 16));
	if (d->last_ext) {
		uint32_t h = get(d, d->last_ext, 4);
		put(d, d->last_ext, 4, (h & 0xFFFFFu) | ((uint32_t)off << 20));
	}
	d->last_ext = (uint16_t)off;
	d->pcie = 1;
	d->next_ext_off = (uint16_t)((off + len + 3) & ~3u);
	return (int)off;
}

int fb_add_msix(struct fb_dev *d, u16 table_size, u8 bir, u32 toff, u8 pba_bir, u32 pba_off)
{
	if (table_size < 1 || table_size > 2048)
		return -1;
	int off = fb_add_cap(d, 0x11, 12);
	if (off < 0)
		return -1;
	put(d, off + 2, 2, (uint32_t)(table_size - 1));
	put(d, off + 4, 4, (toff & ~7u) | (bir & 7u));
	put(d, off + 8, 4, (pba_off & ~7u) | (pba_bir & 7u));
	d->wm[off + 3] = 0xC0;                  /* function mask (14), enable (15) */
	return off;
}

int fb_add_msi(struct fb_dev *d, int is64)
{
	int len = is64 ? 14 : 10;
	int off = fb_add_cap(d, 0x05, (u8)len);
	if (off < 0)
		return -1;
	put(d, off + 2, 2, is64 ? 0x0080 : 0);
	d->wm[off + 2] = 0x71;                  /* enable, multiple message enable */
	wmask(d, off + 4, (unsigned)len - 4, 0xFF);
	return off;
}

int fb_add_virtio_cap(struct fb_dev *d, u8 cfg_type, u8 bar, u32 offset, u32 length)
{
	int off = fb_add_cap(d, 0x09, 16);
	if (off < 0)
		return -1;
	d->cfg[off + 2] = 16;
	d->cfg[off + 3] = cfg_type;
	d->cfg[off + 4] = bar;
	put(d, off + 8, 4, offset);
	put(d, off + 12, 4, length);
	return off;
}

void fb_cap_set_next(struct fb_dev *d, int off, int next)
{
	if (off == 0)
		d->cfg[R_CAPPTR] = (uint8_t)next;
	else if (off > 0 && off < 255)
		d->cfg[off + 1] = (uint8_t)next;
}

void fb_ext_cap_set_next(struct fb_dev *d, int off, int next)
{
	if (off >= 0x100 && off + 4 <= FB_CFG_SIZE) {
		uint32_t h = get(d, off, 4);
		put(d, off, 4, (h & 0xFFFFFu) | ((uint32_t)(next & 0xFFF) << 20));
	}
}

/* ---- backdoor ----------------------------------------------------------------------------- */
void fb_set_wmask(struct fb_dev *d, u16 off, u16 len, u8 m) { wmask(d, off, len, m); }
void fb_set_w1c(struct fb_dev *d, u16 off, u16 len, u8 m)
{
	for (unsigned i = 0; i < len && off + i < FB_CFG_SIZE; i++)
		d->w1c[off + i] = m;
}
uint32_t fb_peek(const struct fb_dev *d, u16 off, int w) { return off + w <= FB_CFG_SIZE ? get(d, off, w) : 0; }
void fb_poke(struct fb_dev *d, u16 off, int w, uint32_t v) { if (off + w <= FB_CFG_SIZE) put(d, off, w, v); }

struct fakebus *fb_topology_simple(u16 vendor, u16 device, u32 class_code)
{
	struct fakebus *fb = fb_new();
	if (!fb)
		return NULL;
	fb_add_host_bridge(fb, 0, 0, 0, 0, 0x8086, 0x29c0);
	fb_add_dev(fb, 0, 0, 1, 0, vendor, device, class_code, 1);
	return fb;
}

/* ---- access path -------------------------------------------------------------------------- */
static int routed(struct fakebus *fb, u16 seg, u8 bus)
{
	unsigned cur = bus;
	if (!fb->enforce_routing)
		return 1;
	for (int guard = 0; guard < 256; guard++) {
		struct fb_dev *best = NULL;
		if (cur == 0)
			return 1;
		for (int i = 0; i < fb->ndev; i++) {
			struct fb_dev *b = fb->dev[i];
			if (!b->is_bridge || b->addr.seg != seg)
				continue;
			unsigned sec = b->cfg[0x19], sub = b->cfg[0x1A];
			/* the bridge must forward bus `cur` (its own bus on the way up) and the target bus */
			if (sec == 0 || cur < sec || cur > sub || bus < sec || bus > sub)
				continue;
			if (!best || sec > best->cfg[0x19])
				best = b;
		}
		if (!best || best->addr.bus == cur)
			return 0;
		cur = best->addr.bus;
	}
	return 0;
}

static void log_access(struct fakebus *fb, int wr, struct ax_pci_addr a, u16 off, int w, uint32_t v, int valid)
{
	struct fb_access *e = &fb->log[fb->log_n % FB_LOG_SIZE];
	e->is_write = (uint8_t)wr; e->width = (uint8_t)w; e->valid = (uint8_t)valid;
	e->addr = a; e->off = off; e->val = v;
	fb->log_n++;
}

const struct fb_access *fb_log_at(const struct fakebus *fb, unsigned i)
{
	if (i >= fb->log_n || i >= FB_LOG_SIZE)
		return NULL;
	return &fb->log[(fb->log_n - 1 - i) % FB_LOG_SIZE];
}

/* Returns the device if this access reaches one, NULL otherwise. Sets *legal if shape is valid. */
static struct fb_dev *target(struct fb_view *v, struct ax_pci_addr a, u16 off, u8 w, int *legal)
{
	struct fakebus *fb = v->fb;
	unsigned limit = v->legacy ? 256 : FB_CFG_SIZE;
	*legal = 0;
	if ((w != 1 && w != 2 && w != 4) || (off % w) || (unsigned)off + w > limit || a.dev > 31 || a.fn > 7) {
		fb->bad_access++;
		return NULL;
	}
	*legal = 1;
	if (!routed(fb, a.seg, a.bus)) {
		fb->unrouted++;
		return NULL;
	}
	return fb_find(fb, a.seg, a.bus, a.dev, a.fn);
}

static u32 view_read(void *ctx, struct ax_pci_addr a, u16 off, u8 w)
{
	struct fb_view *v = ctx;
	struct fakebus *fb = v->fb;
	int legal;
	struct fb_dev *d = target(v, a, off, w, &legal);
	uint32_t val = ones(w == 1 || w == 2 || w == 4 ? w : 4);
	fb->reads++;
	if (w <= 4) fb->reads_w[w]++;
	if (legal && !d)
		fb->absent_reads++;
	if (d && (d->pcie || off < 256))
		val = get(d, off, w);
	log_access(fb, 0, a, off, w, val, legal && d != NULL);
	return val;
}

static void view_write(void *ctx, struct ax_pci_addr a, u16 off, u8 w, u32 val)
{
	struct fb_view *v = ctx;
	struct fakebus *fb = v->fb;
	int legal;
	struct fb_dev *d = target(v, a, off, w, &legal);
	fb->writes++;
	if (w <= 4) fb->writes_w[w]++;
	log_access(fb, 1, a, off, w, val, legal && d != NULL);
	if (!d || !(d->pcie || off < 256))
		return;
	for (int i = 0; i < w; i++) {
		unsigned o = off + i;
		uint8_t b = (uint8_t)(val >> (8 * i)), old = d->cfg[o];
		fb->w1c_cleared += (unsigned)__builtin_popcount(old & d->w1c[o] & b);   /* per bit */
		d->cfg[o] = (uint8_t)((old & ~d->wm[o] & ~d->w1c[o]) | (b & d->wm[o]) | (old & d->w1c[o] & ~b));
	}
}

struct ax_pci_ops fb_ops(struct fakebus *fb)
{
	struct ax_pci_ops o = { view_read, view_write, &fb->ecam_view };
	return o;
}

struct ax_pci_ops fb_ops_legacy(struct fakebus *fb)
{
	struct ax_pci_ops o = { view_read, view_write, &fb->legacy_view };
	return o;
}
