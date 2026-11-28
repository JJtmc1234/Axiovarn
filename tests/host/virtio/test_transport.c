/* SPDX-License-Identifier: MIT */
/* MOCK: host tests of the virtio 1.x PCI transport (ax_virtio_probe/negotiate/queue_setup/...) against a
 * fake PCI bus and a fake virtio device. Not hardware. Evidence label: host-tested (fake device).
 * Owner: L11-W05 (T032). Written against ax/virtio.h as of agent/L11-W01 b94cc2b5.
 * STATUS: UNRUN until it compiles and links against W03's virtio_pci.c / W02's virtqueue.c.
 * AXSRC: kernel/drivers/virtio/virtio_pci.c kernel/drivers/virtio/virtqueue.c kernel/drivers/pci/pci_cap.c kernel/drivers/pci/pci_access.c
 *
 * Every case is a check function returning 1 (pass) or 0, plus a NEGATIVE CONTROL: the same check run
 * on a deliberately broken device (or a doctored observation) must return 0. A check that cannot
 * fail is reported as AXV-TEST FAIL (control did not trip).
 *
 * Layout of the fake function: modern virtio-net at 00:03.0, all four regions in BAR4 (arena):
 * common @0x0000, notify @0x1000, isr @0x2000, device cfg @0x3000. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <unistd.h>
#include <ax/pci.h>
#include <ax/virtio.h>
#include "fakebus.h"
#include "fakedev.h"

#define ARENA_LEN 0x4000u
#define OFF_COMMON 0x0000u
#define OFF_NOTIFY 0x1000u
#define OFF_ISR    0x2000u
#define OFF_DEVCFG 0x3000u
#define NOTIFY_MULT 4u

#ifndef ENODEV
#include <errno.h>
#endif

static int n_checks, n_fail;
#define AXV_FAIL(msg) do { printf("AXV-TEST FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); n_fail++; } while (0)

/* ---------------- environment: fake bus + fake device + fake machine ------------------------- */
struct env {
	struct fakebus *fb;
	struct fb_dev *fdev;
	struct ax_pci_dev pci;
	struct fakedev dev;
	struct fd_clock clk;
	unsigned char *arena;          /* what ax_pci_map_bar hands out; 0 = BAR unassigned */
	int map_calls;
	struct ax_virtio_ops ops;
	struct ax_virtio_dev vd;
	int dma_allocs, dma_frees;
};
static struct env *g_env;          /* stubs below need to find the active env */

/* stubs for kernel entry points the transport calls; the real pci_cap.c / pci_access.c are linked */
void *ax_pci_map_bar(const struct ax_pci_dev *d, int bar)
{
	struct env *e = g_env;
	(void)d;
	e->map_calls++;
	if (bar != 4 || d->bar[4].base == 0 || d->bar[4].size == 0)
		return NULL;                       /* same contract as the real one: unassigned -> NULL */
	return e->arena;
}
/* the real ax_pci_enable (pci_access.c) runs on the fake bus. Kernel pieces outside the unit under test: */
void *ax_alloc(size_t n) { return calloc(1, n ? n : 1); }
void ax_free(void *p) { free(p); }
/* virtio_ops.c (real-hardware backend) is not linked; every test passes its own ops table */
const struct ax_virtio_ops *ax_virtio_default_ops(void) { return &g_env->ops; }

static int region_of(struct env *e, const void *addr, uint32_t *off)
{
	uintptr_t a = (uintptr_t)addr, b = (uintptr_t)e->arena;
	uint32_t o;
	if (!e->arena || a < b || a >= b + ARENA_LEN)
		return 0;
	o = (uint32_t)(a - b);
	if (o >= OFF_DEVCFG) { *off = o - OFF_DEVCFG; return FD_REG_DEVICE; }
	if (o >= OFF_ISR)    { *off = o - OFF_ISR;    return FD_REG_ISR; }
	if (o >= OFF_NOTIFY) { *off = o - OFF_NOTIFY; return FD_REG_NOTIFY; }
	*off = o - OFF_COMMON; return FD_REG_COMMON;
}
static u64 t_mmio_read(void *c, const void *addr, u8 w)
{
	struct env *e = c; uint32_t off; int r = region_of(e, addr, &off);
	if (!r) { e->dev.bad_access++; return ~0ull; }
	return fd_read(&e->dev, r, off, w);
}
static void t_mmio_write(void *c, void *addr, u8 w, u64 v)
{
	struct env *e = c; uint32_t off; int r = region_of(e, addr, &off);
	if (!r) { e->dev.bad_access++; return; }
	fd_write(&e->dev, r, off, w, v);
}
static u64 t_now(void *c) { return fd_now_us(&((struct env *)c)->clk); }
static void t_delay(void *c, u32 us) { fd_delay_us(&((struct env *)c)->clk, us); }
static void *t_dma_alloc(void *c, usize size, usize align, u64 *phys)
{
	struct env *e = c; void *p = NULL;
	if (align < sizeof(void *)) align = sizeof(void *);
	if (posix_memalign(&p, align, size ? size : 1)) return NULL;
	memset(p, 0, size);
	e->dma_allocs++;
	*phys = (u64)(uintptr_t)p;             /* identity "physical" address */
	return p;
}
static void t_dma_free(void *c, void *v, usize size) { (void)size; ((struct env *)c)->dma_frees++; free(v); }
static u64 t_v2p(void *c, const void *v) { (void)c; return (u64)(uintptr_t)v; }
static void t_barrier(void *c, int k) { (void)c; (void)k; __sync_synchronize(); }

/* virtio vendor cap with body bytes poked in (fb_add_virtio_cap makes only 16-byte caps, notify needs 20) */
static int add_vcap(struct fb_dev *d, u8 type, u8 bar, u32 off, u32 len, u32 mult)
{
	int o = fb_add_cap(d, 0x09, type == AX_VIRTIO_PCI_CAP_NOTIFY_CFG ? 20 : 16);
	if (o < 0) return o;
	fb_poke(d, (u16)(o + 2), 1, type == AX_VIRTIO_PCI_CAP_NOTIFY_CFG ? 20 : 16);
	fb_poke(d, (u16)(o + 3), 1, type);
	fb_poke(d, (u16)(o + 4), 1, bar);
	fb_poke(d, (u16)(o + 8), 4, off);
	fb_poke(d, (u16)(o + 12), 4, len);
	if (type == AX_VIRTIO_PCI_CAP_NOTIFY_CFG)
		fb_poke(d, (u16)(o + 16), 4, mult);
	return o;
}

struct opts {                      /* how to build the device for one scenario */
	int no_common, no_notify, no_isr, no_devcfg;
	int malformed_first;           /* a cap with bar 7 placed before the good ones */
	int bar_unassigned;
	int no_version1;
	uint32_t notify_mult;          /* 0 = NOTIFY_MULT */
	int knob_no_features_ok;
	int q1_size;                   /* queue 1 device size (0 = unavailable) */
	int malformed_common_only;     /* the only common cap is malformed */
	int reset_never_acks;          /* device ignores the reset write */
};

static void env_build(struct env *e, const struct opts *o)
{
	struct ax_pci_ops pops;
	uint64_t offered = 0x1ull | (o->no_version1 ? 0 : FD_VIRTIO_F_VERSION_1);
	memset(e, 0, sizeof *e);
	g_env = e;
	e->fb = fb_new();
	fb_add_host_bridge(e->fb, 0, 0, 0, 0, 0x8086, 0x29c0);
	e->fdev = fb_add_dev(e->fb, 0, 0, 3, 0, 0x1af4, 0x1041, 0x020000, 1);
	if (o->malformed_first || o->malformed_common_only)
		add_vcap(e->fdev, AX_VIRTIO_PCI_CAP_COMMON_CFG, 7 /* bar > 5: malformed */, 0, 0x38, 0);
	if (!o->no_common && !o->malformed_common_only)
		add_vcap(e->fdev, AX_VIRTIO_PCI_CAP_COMMON_CFG, 4, OFF_COMMON, 0x38, 0);
	if (!o->no_notify)
		add_vcap(e->fdev, AX_VIRTIO_PCI_CAP_NOTIFY_CFG, 4, OFF_NOTIFY, 0x100, o->notify_mult ? o->notify_mult : NOTIFY_MULT);
	if (!o->no_isr)
		add_vcap(e->fdev, AX_VIRTIO_PCI_CAP_ISR_CFG, 4, OFF_ISR, 4, 0);
	if (!o->no_devcfg)
		add_vcap(e->fdev, AX_VIRTIO_PCI_CAP_DEVICE_CFG, 4, OFF_DEVCFG, 0x40, 0);
	pops = fb_ops(e->fb);
	ax_pci_set_ops(&pops);
	/* pops points into fb: valid while e->fb lives; ax_pci_set_ops copies or keeps the pointer, either is fine */
	e->pci.addr = e->fdev->addr;
	e->pci.vendor = 0x1af4; e->pci.device = 0x1041; e->pci.class_code = 0x020000;
	e->pci.header_type = 0;
	e->pci.bar[4].type = AX_PCI_BAR_MEM32;
	e->pci.bar[4].size = ARENA_LEN;
	e->pci.bar[4].base = o->bar_unassigned ? 0 : 0xFEBF0000u;
	e->arena = calloc(1, ARENA_LEN);
	fd_init(&e->dev, offered, 2);
	fd_set_queue(&e->dev, 0, 256, 0);
	fd_set_queue(&e->dev, 1, (uint16_t)o->q1_size, 3);
	e->dev.knob_no_features_ok = o->knob_no_features_ok;
	e->dev.knob_reset_never_acks = o->reset_never_acks;
	e->ops = (struct ax_virtio_ops){ t_mmio_read, t_mmio_write, t_now, t_delay, t_dma_alloc, t_dma_free,
					 t_v2p, t_barrier, e };
}
static void env_free(struct env *e)
{
	ax_virtio_free(&e->vd);
	fb_free(e->fb);
	free(e->arena);
}

/* Persisting struct opts: tests always start from a good device, then change one thing */
static struct opts good(void) { struct opts o; memset(&o, 0, sizeof o); o.q1_size = 128; return o; }

/* ---------------- checks (return 1 = device behaved as the spec/contract says) ---------------- */
static int check_four_caps(const struct opts *o)
{
	struct env e; int rc, ok;
	env_build(&e, o);
	rc = ax_virtio_probe(&e.pci, &e.ops, &e.vd);
	ok = rc == 0 && e.vd.regs.common && e.vd.regs.notify && e.vd.regs.isr && e.vd.regs.devcfg &&
	     e.vd.regs.notify_mult == NOTIFY_MULT && e.vd.regs.devcfg_len == 0x40 &&
	     (unsigned char *)e.vd.regs.common == e.arena + OFF_COMMON &&
	     (unsigned char *)e.vd.regs.notify == e.arena + OFF_NOTIFY &&
	     (unsigned char *)e.vd.regs.isr == e.arena + OFF_ISR &&
	     (unsigned char *)e.vd.regs.devcfg == e.arena + OFF_DEVCFG;
	env_free(&e);
	return ok;
}
static int check_malformed_skipped(const struct opts *o)
{
	struct env e; int rc, ok;
	env_build(&e, o);
	rc = ax_virtio_probe(&e.pci, &e.ops, &e.vd);   /* malformed cap first; later good caps must still be found */
	ok = rc == 0 && e.vd.regs.common && e.vd.regs.notify && e.vd.regs.devcfg;
	env_free(&e);
	return ok;
}
static int check_missing_common_enodev(const struct opts *o)
{
	struct env e; int rc, ok;
	env_build(&e, o);
	rc = ax_virtio_probe(&e.pci, &e.ops, &e.vd);
	ok = rc == -ENODEV;
	env_free(&e);
	return ok;
}
static int check_no_version1(const struct opts *o)
{
	struct env e; int rc, ok = 0; unsigned i; int saw_failed = 0;
	env_build(&e, o);
	if (ax_virtio_probe(&e.pci, &e.ops, &e.vd) != 0) { env_free(&e); return 0; }
	rc = ax_virtio_negotiate(&e.vd, ~0ull, 0, NULL);
	for (i = 0; i < e.dev.status_log_n; i++)
		if (e.dev.status_log[i] & FD_ST_FAILED) saw_failed = 1;
	ok = rc == -ENOTSUP && saw_failed && e.vd.features_negotiated == 0 &&
	     !(e.dev.status_log[e.dev.status_log_n - 1] & FD_ST_FEATOK);
	env_free(&e);
	return ok;
}
static int check_features_ok_refused(const struct opts *o)
{
	struct env e; int rc, ok; unsigned i; int saw_failed = 0;
	env_build(&e, o);
	if (ax_virtio_probe(&e.pci, &e.ops, &e.vd) != 0) { env_free(&e); return 0; }
	rc = ax_virtio_negotiate(&e.vd, ~0ull, 0, NULL);
	for (i = 0; i < e.dev.status_log_n; i++)
		if (e.dev.status_log[i] & FD_ST_FAILED) saw_failed = 1;
	/* device left FAILED then reset: last status write is 0 (reset), device ends at 0 */
	ok = rc == -ENODEV && saw_failed && e.dev.status_log[e.dev.status_log_n - 1] == 0 && e.dev.status == 0;
	env_free(&e);
	return ok;
}

/* order predicate is pure so it can be run on a doctored log (negative control) */
static int order_ok(const uint8_t *log, unsigned n)
{
	static const uint8_t want[] = { FD_ST_ACK, FD_ST_ACK | FD_ST_DRIVER,
					FD_ST_ACK | FD_ST_DRIVER | FD_ST_FEATOK,
					FD_ST_ACK | FD_ST_DRIVER | FD_ST_FEATOK | FD_ST_DRIVEROK };
	unsigned i, w = 0;
	if (n == 0 || log[0] != 0)           /* first write is the reset */
		return 0;
	for (i = 1; i < n; i++) {
		if (w < 4 && log[i] == want[w]) w++;
		else if (log[i] & FD_ST_FAILED) return 0;   /* nothing fails in the good path */
		else if (log[i] == 0) return 0;              /* nor resets again */
	}
	return w == 4;
}
static int check_status_order(const struct opts *o)
{
	struct env e; int ok = 0; struct ax_virtqueue *vq = NULL; u64 neg = 0;
	env_build(&e, o);
	if (ax_virtio_probe(&e.pci, &e.ops, &e.vd) == 0 &&
	    ax_virtio_negotiate(&e.vd, 0, 0, &neg) == 0 &&
	    ax_virtio_queue_setup(&e.vd, 0, 0, &vq) == 0 && ax_virtio_start(&e.vd) == 0) {
		/* queue enabled strictly after FEATURES_OK and strictly before DRIVER_OK */
		unsigned feat_seq = 0, ok_seq = 0, i;
		for (i = 0; i < e.dev.status_log_n; i++) {
			if (e.dev.status_log[i] & FD_ST_DRIVEROK) ok_seq = e.dev.status_seq[i];
			else if (e.dev.status_log[i] & FD_ST_FEATOK && !feat_seq) feat_seq = e.dev.status_seq[i];
		}
		ok = order_ok(e.dev.status_log, e.dev.status_log_n) && neg & FD_VIRTIO_F_VERSION_1 &&
		     e.dev.q[0].enable_seq > feat_seq && e.dev.q[0].enable_seq < ok_seq &&
		     e.dev.bad_access == 0 &&     /* every register access used the spec width */
		     ax_virtio_status(&e.vd) == 0x0F && e.dev.status == 0x0F;   /* ACK|DRIVER|FEATURES_OK|DRIVER_OK */
	}
	env_free(&e);
	return ok;
}
static int check_queue_addrs(const struct opts *o, int doctor)
{
	struct env e; int ok = 0; struct ax_virtqueue *vq = NULL;
	env_build(&e, o);
	if (ax_virtio_probe(&e.pci, &e.ops, &e.vd) == 0 && ax_virtio_negotiate(&e.vd, 0, 0, NULL) == 0 &&
	    ax_virtio_queue_setup(&e.vd, 0, 0, &vq) == 0) {
		struct fd_queue *q = &e.dev.q[0];
		uint64_t n = ax_vq_size(vq);
		if (doctor) q->driver += 2;       /* observation doctored: wrong avail address */
		ok = n == 256 && q->enable == 1 && q->desc != 0 && (q->desc & 15) == 0 &&
		     q->driver == q->desc + AX_VRING_AVAIL_OFF(n) &&
		     q->device == q->desc + AX_VRING_USED_OFF(n) && (q->device & 3) == 0 &&
		     q->size == 256 && e.dma_allocs == 1;
	}
	env_free(&e);
	return ok;
}
static int check_queue_size_zero(const struct opts *o)
{
	struct env e; int ok = 0; struct ax_virtqueue *vq = (struct ax_virtqueue *)0x1;
	env_build(&e, o);
	if (ax_virtio_probe(&e.pci, &e.ops, &e.vd) == 0 && ax_virtio_negotiate(&e.vd, 0, 0, NULL) == 0) {
		int rc = ax_virtio_queue_setup(&e.vd, 1, 0, &vq);
		ok = rc == -ENODEV && e.dev.q[1].enable == 0 && e.dma_allocs == 0 &&
		     ax_virtio_queue_notify_addr(&e.vd, 1) == NULL;
	}
	env_free(&e);
	return ok;
}
static int check_notify_math(const struct opts *o)
{
	struct env e; int ok = 0; struct ax_virtqueue *vq0 = NULL, *vq1 = NULL;
	env_build(&e, o);
	if (ax_virtio_probe(&e.pci, &e.ops, &e.vd) == 0 && ax_virtio_negotiate(&e.vd, 0, 0, NULL) == 0 &&
	    ax_virtio_queue_setup(&e.vd, 0, 0, &vq0) == 0 && ax_virtio_queue_setup(&e.vd, 1, 0, &vq1) == 0) {
		/* queue 1 has queue_notify_off 3, multiplier 4 -> byte 12 of the notify region */
		unsigned char *want0 = e.arena + OFF_NOTIFY + 0u * NOTIFY_MULT;
		unsigned char *want1 = e.arena + OFF_NOTIFY + 3u * NOTIFY_MULT;
		ok = (unsigned char *)ax_virtio_queue_notify_addr(&e.vd, 0) == want0 &&
		     (unsigned char *)ax_virtio_queue_notify_addr(&e.vd, 1) == want1;
		if (ok) {                           /* and a kick really stores the queue index there */
			struct ax_vq_buf b = { (u64)0x1000, 16, false };
			static int cookie;
			e.dev.notify_log_n = 0;
			ok = ax_vq_add(vq1, &b, 1, &cookie) == 0;
			ax_vq_kick(vq1);
			ok = ok && e.dev.notify_log_n == 1 && e.dev.notify_log[0].off == 3u * NOTIFY_MULT &&
			     (e.dev.notify_log[0].val & 0xffff) == 1;
		}
	}
	env_free(&e);
	return ok;
}
static int check_bar_unassigned(const struct opts *o)
{
	struct env e; int rc, ok;
	env_build(&e, o);
	rc = ax_virtio_probe(&e.pci, &e.ops, &e.vd);
	ok = rc < 0 && e.dev.writes == 0 && e.dev.reads == 0;   /* error, and the device was never touched */
	env_free(&e);
	return ok;
}


/* Bring a device to "one queue set up, DRIVER_OK" with a short reset timeout. Returns 1 on success. */
static int bring_up(struct env *e, struct ax_virtqueue **vq)
{
	return ax_virtio_probe(&e->pci, &e->ops, &e->vd) == 0 && ax_virtio_negotiate(&e->vd, 0, 0, NULL) == 0 &&
	       ax_virtio_queue_setup(&e->vd, 0, 0, vq) == 0 && ax_virtio_start(&e->vd) == 0;
}
/* reset never acknowledged: -ETIMEDOUT, queues poisoned (add -> -EIO), free -> -EBUSY and the ring
 * memory is still held (DMA baseline: 1 alloc, 0 frees). Then a later confirmed reset recovers. */
static int check_reset_timeout(const struct opts *o)
{
	struct env e; struct ax_virtqueue *vq = NULL; int ok = 0;
	/* probe resets the device and needs it to ack; flip the knob only after bring-up */
	struct opts p = *o; p.reset_never_acks = 0;
	env_build(&e, &p);
	if (bring_up(&e, &vq)) {
		struct ax_vq_buf b = { 0x1000, 16, false };
		static int cookie;
		int r1, r_add, r_free; unsigned allocs, frees;
		e.dev.knob_reset_never_acks = o->reset_never_acks;
		e.vd.reset_timeout_us = 2000;
		r1 = ax_virtio_reset(&e.vd);
		r_add = ax_vq_add(vq, &b, 1, &cookie);
		r_free = ax_virtio_free(&e.vd);
		allocs = (unsigned)e.dma_allocs; frees = (unsigned)e.dma_frees;
		ok = r1 == -ETIMEDOUT && ax_vq_poisoned(vq) && r_add == -EIO && r_free == -EBUSY &&
		     allocs == 1 && frees == 0 && e.clk.now >= 2000;
		/* recovery: device now acks, reset is confirmed, free releases the held rings */
		e.dev.knob_reset_never_acks = 0;
		if (ok) ok = ax_virtio_reset(&e.vd) == 0 && ax_virtio_free(&e.vd) == 0 && e.dma_frees == 1;
	}
	env_free(&e);
	return ok;
}
/* confirmed reset: free 0, DMA baseline restored (allocs == frees), second free 0 and no double free */
static int check_free_idempotent(const struct opts *o)
{
	struct env e; struct ax_virtqueue *vq = NULL; int ok = 0;
	struct opts p = *o; p.reset_never_acks = 0;
	env_build(&e, &p);
	if (bring_up(&e, &vq)) {
		int r_reset, r_free1, r_free2; unsigned frees1;
		e.dev.knob_reset_never_acks = o->reset_never_acks;
		e.vd.reset_timeout_us = 2000;
		r_reset = ax_virtio_reset(&e.vd);
		r_free1 = ax_virtio_free(&e.vd);
		frees1 = (unsigned)e.dma_frees;
		r_free2 = ax_virtio_free(&e.vd);
		ok = r_reset == 0 && r_free1 == 0 && e.dma_allocs == 1 && frees1 == 1 &&
		     r_free2 == 0 && e.dma_frees == 1;
	}
	env_free(&e);
	return ok;
}

/* ---------------- runner ---------------- */
typedef int (*check_fn)(const struct opts *);
static void run_case(const char *name, check_fn fn, struct opts good_o, struct opts bad_o)
{
	int g = fn(&good_o), b;
	n_checks++;
	if (!g) { printf("AXV-TEST FAIL %s: good device did not pass\n", name); n_fail++; }
	b = fn(&bad_o);
	n_checks++;
	if (b) { printf("AXV-TEST FAIL %s: NEGATIVE CONTROL did not trip (check cannot fail)\n", name); n_fail++; }
	printf("AXV-TEST %s %s (control %s)\n", name, g ? "ok" : "bad", b ? "NOT tripped" : "tripped");
}

/* Not dumpable before main (a wrapper's prctl would be reset by execve), no core file either. */
__attribute__((constructor)) static void no_core(void)
{
	struct rlimit rl = {0, 0};
	prctl(PR_SET_DUMPABLE, 0);
	setrlimit(RLIMIT_CORE, &rl);
}

int main(void)
{
	struct opts g = good(), b;

	b = g; b.no_isr = 1;                   /* control: one cap missing, so "finds all four" must fail */
	run_case("four_caps", check_four_caps, g, b);

	b = g; b.malformed_common_only = 1;    /* control: the only common cap is malformed, no later one exists */
	{ struct opts gm = g; gm.malformed_first = 1;
	  run_case("malformed_cap_skipped", check_malformed_skipped, gm, b); }

	{ struct opts gn = g; gn.no_common = 1; b = g; /* control: common cap present, probe must NOT be ENODEV */
	  run_case("missing_common_enodev", check_missing_common_enodev, gn, b); }

	{ struct opts gn = g; gn.no_version1 = 1; b = g; /* control: device offers VERSION_1, negotiate succeeds */
	  run_case("no_version1_refused", check_no_version1, gn, b); }

	{ struct opts gn = g; gn.knob_no_features_ok = 1; b = g; /* control: device accepts FEATURES_OK */
	  run_case("features_ok_refused", check_features_ok_refused, gn, b); }

	{ /* status order: control is a doctored log with DRIVER_OK before FEATURES_OK */
	  struct env e; static const uint8_t bad_log[] = { 0, 1, 3, 15, 11 }, good_log[] = { 0, 1, 3, 11, 15 };
	  int go = check_status_order(&g), pure_good = order_ok(good_log, 5), pure_bad = order_ok(bad_log, 5);
	  (void)e; n_checks += 3;
	  if (!go) { printf("AXV-TEST FAIL status_order: good device did not pass\n"); n_fail++; }
	  if (!pure_good) { printf("AXV-TEST FAIL status_order: predicate rejects the right order\n"); n_fail++; }
	  if (pure_bad) { printf("AXV-TEST FAIL status_order: NEGATIVE CONTROL did not trip\n"); n_fail++; }
	  printf("AXV-TEST status_order %s (control %s)\n", go ? "ok" : "bad", pure_bad ? "NOT tripped" : "tripped"); }

	{ int ok0 = check_queue_addrs(&g, 0), ok1 = check_queue_addrs(&g, 1);
	  n_checks += 2;
	  if (!ok0) { printf("AXV-TEST FAIL queue_addrs: good device did not pass\n"); n_fail++; }
	  if (ok1) { printf("AXV-TEST FAIL queue_addrs: NEGATIVE CONTROL (doctored avail address) did not trip\n"); n_fail++; }
	  printf("AXV-TEST queue_addrs %s (control %s)\n", ok0 ? "ok" : "bad", ok1 ? "NOT tripped" : "tripped"); }

	{ struct opts gz = g; gz.q1_size = 0; b = g; /* control: queue 1 has size 128 so setup succeeds */
	  run_case("queue_size_zero_unavailable", check_queue_size_zero, gz, b); }

	{ struct opts gm = g; gm.q1_size = 128; b = g; b.notify_mult = 8; /* control: multiplier 8, expectation 4 */
	  run_case("notify_offset_math", check_notify_math, gm, b); }

	{ struct opts gb = g; gb.bar_unassigned = 1; b = g; /* control: BAR assigned, probe succeeds */
	  run_case("bar_unassigned_error", check_bar_unassigned, gb, b); }

	{ struct opts gr = g; gr.reset_never_acks = 1; b = g; /* control: device acks reset, so no timeout */
	  run_case("reset_timeout_poison_ebusy", check_reset_timeout, gr, b); }

	{ struct opts bn = g; bn.reset_never_acks = 1; /* control: device never acks, so free must not succeed */
	  run_case("confirmed_reset_free_idempotent", check_free_idempotent, g, bn); }

	printf("AXV-TEST transport: %d checks, %d failed\n", n_checks, n_fail);
	printf(n_fail ? "AXV-TEST RESULT FAIL\n" : "AXV-TEST RESULT PASS\n");
	fflush(stdout);
	_exit(n_fail != 0);
}
