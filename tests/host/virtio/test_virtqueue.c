/* SPDX-License-Identifier: MIT */
/* Ring mechanics only; forged used id/len/idx and poisoning are in test_vq_forged.c (W02).
 * Host tests (HOST-TESTED, not QEMU) of kernel/drivers/virtio/virtqueue.c against a fake
 * device (fake_vdev.c). API per agents/L11/T032-API-DECISIONS.md:
 *   int ax_vq_add(vq, bufs, n, cookie)   0 / -ENOSPC / -EIO (poisoned) / -EINVAL, 1<=n<=16, n<=size
 *   int ax_vq_get(vq, void **cookie, uint32_t *len)   0 / -EAGAIN / -EPROTO (poisons the queue)
 * No assert/abort: failures print AXV-TEST FAIL and exit 1 through _exit. */
#include <ax/virtio.h>
#include "virtqueue.h"
#include "fake_vdev.h"
#include "../dma/fake_phys.h"
#include <ax/dma.h>
#include <stdio.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>

static int fails, cur_fail;
static const char *cur;
#define CHECK(c) do { if (!(c)) { printf("AXV-TEST virtqueue: FAIL %s %s:%d %s\n", cur, __FILE__, __LINE__, #c); cur_fail++; } } while (0)

static struct fvd dev;
static struct ax_virtqueue *vq;
static void *t_dma_alloc(void *c, usize s, usize a, u64 *ph) { (void)c; uint64_t p = 0; void *v = ax_dma_alloc_flags(s, a, AX_DMA_32BIT, &p); *ph = p; return v; }
static void t_dma_free(void *c, void *v, usize s) { (void)c; ax_dma_free(v, s); }
static void t_barrier(void *c, int k) { (void)c; (void)k; __sync_synchronize(); }
static const struct ax_virtio_ops ops = { .dma_alloc = t_dma_alloc, .dma_free = t_dma_free, .barrier = t_barrier };
static void on_notify(void *c, uint16_t qi) { (void)qi; fvd_notify(c); }

static int setup(const char *name, uint16_t qsize)
{
	cur = name; cur_fail = 0;
	fake_phys_reset(0x100000, 512);
	u64 d, a, u;
	if (ax_vq_create(&vq, &ops, 0, qsize, on_notify, &dev) != 0) {
		printf("AXV-TEST virtqueue: FAIL %s create\n", name); fails++; return -1;
	}
	ax_vq_ring_phys(vq, &d, &a, &u);
	fvd_attach(&dev, qsize, d, a, u);
	return 0;
}
static void done(void)
{
	ax_vq_destroy(vq, true); vq = NULL;
	printf("AXV-TEST virtqueue: %s %s\n", cur_fail ? "FAIL" : "PASS", cur);
	if (cur_fail) fails++;
}

static uint64_t bufphys(size_t sz)
{
	uint64_t p; ax_dma_alloc(sz, 16, &p);
	return p;
}
/* get() returning 0 with exactly this cookie and length */
static int got(void *want, uint32_t wlen)
{
	void *c = NULL; uint32_t l = 0xdead;
	int r = ax_vq_get(vq, &c, &l);
	return r == 0 && c == want && l == wlen;
}
static int get_rc(void) { void *c = NULL; uint32_t l = 0; return ax_vq_get(vq, &c, &l); }

static void t_single(void)
{
	if (setup("single add/kick/get", 8)) return;
	uint64_t p = bufphys(64);
	struct ax_vq_buf b = { p, 64, false };
	int cookie = 7;
	CHECK(ax_vq_free_descs(vq) == 8 && ax_vq_size(vq) == 8);
	CHECK(ax_vq_add(vq, &b, 1, &cookie) == 0);
	CHECK(ax_vq_free_descs(vq) == 7);
	CHECK(dev.notifies == 0);
	ax_vq_kick(vq);
	CHECK(dev.notifies == 1);
	CHECK(fvd_pending(&dev) == 1);
	CHECK(get_rc() == -EAGAIN);                    /* nothing used yet */
	CHECK(!ax_vq_poisoned(vq));
	struct fvd_req r;
	CHECK(fvd_take(&dev, &r) == 0 && r.chain_ok && r.ndesc == 1 && r.addr[0] == p && r.len[0] == 64);
	fvd_complete(&dev, &r, 0);
	CHECK(got(&cookie, 0));
	CHECK(ax_vq_free_descs(vq) == 8);
	CHECK(get_rc() == -EAGAIN);
	done();
}

static void t_chain(void)
{
	if (setup("chain of 3 (2 readable, 1 writable)", 8)) return;
	uint64_t p = bufphys(256);
	struct ax_vq_buf b[3] = { { p, 16, false }, { p + 16, 32, false }, { p + 64, 100, true } };
	int ck;
	CHECK(ax_vq_add(vq, b, 3, &ck) == 0);
	CHECK(ax_vq_free_descs(vq) == 5);
	ax_vq_kick(vq);
	struct fvd_req r;
	CHECK(fvd_take(&dev, &r) == 0 && r.chain_ok);
	CHECK(r.ndesc == 3 && r.nreadable == 2 && r.nwritable == 1);
	CHECK(r.readable_bytes == 48 && r.writable_bytes == 100);
	CHECK(r.addr[2] == p + 64 && r.len[2] == 100);
	fvd_complete(&dev, &r, 100);
	CHECK(got(&ck, 100));
	CHECK(ax_vq_free_descs(vq) == 8);               /* the whole chain returns to the free list */
	done();
}

static void t_chain_limits(void)
{
	int ck;
	if (setup("chain length limits (size 4)", 4)) return;
	uint64_t p = bufphys(256);
	struct ax_vq_buf b[20];
	for (int i = 0; i < 20; i++) { b[i].phys = p + i * 8; b[i].len = 8; b[i].device_writes = false; }
	CHECK(ax_vq_add(vq, b, 0, &ck) == -EINVAL);     /* empty chain */
	CHECK(ax_vq_add(vq, b, 5, &ck) == -EINVAL);     /* longer than the queue */
	CHECK(ax_vq_free_descs(vq) == 4);               /* failures leak nothing */
	CHECK(ax_vq_add(vq, b, 4, &ck) == 0);           /* exactly qsize is fine */
	CHECK(ax_vq_free_descs(vq) == 0);
	CHECK(!ax_vq_poisoned(vq));                      /* caller errors never poison */
	done();
	if (setup("chain length limits (size 32, max 16)", 32)) return;
	p = bufphys(256);
	for (int i = 0; i < 20; i++) { b[i].phys = p + i * 8; b[i].len = 8; b[i].device_writes = false; }
	CHECK(ax_vq_add(vq, b, 16, &ck) == 0);
	CHECK(ax_vq_add(vq, b, 17, &ck) == -EINVAL);    /* 1 <= n <= 16 */
	CHECK(ax_vq_free_descs(vq) == 16);
	done();
}

static void t_exhaust_reuse(void)
{
	if (setup("exhaustion and free-list reuse", 4)) return;
	uint64_t p = bufphys(64);
	struct ax_vq_buf b = { p, 8, false };
	int ck[8];
	for (int i = 0; i < 4; i++) CHECK(ax_vq_add(vq, &b, 1, &ck[i]) == 0);
	CHECK(ax_vq_free_descs(vq) == 0);
	CHECK(ax_vq_add(vq, &b, 1, &ck[4]) == -ENOSPC);  /* full */
	CHECK(ax_vq_free_descs(vq) == 0);
	CHECK(!ax_vq_poisoned(vq));
	ax_vq_kick(vq);
	struct fvd_req r[4];
	for (int i = 0; i < 4; i++) CHECK(fvd_take(&dev, &r[i]) == 0);
	fvd_complete(&dev, &r[2], 0);                    /* out of order completion */
	CHECK(got(&ck[2], 0));
	CHECK(ax_vq_free_descs(vq) == 1);
	CHECK(ax_vq_add(vq, &b, 1, &ck[5]) == 0);        /* reuses the freed descriptor */
	CHECK(ax_vq_add(vq, &b, 1, &ck[6]) == -ENOSPC);
	ax_vq_kick(vq);
	struct fvd_req n;
	CHECK(fvd_take(&dev, &n) == 0 && n.head == r[2].head);
	for (int i = 0; i < 4; i++) CHECK(i == 2 || n.head != r[i].head);
	done();
}

static void t_wrap(void)
{
	if (setup("index wrap-around at 65536", 8)) return;
	uint64_t p = bufphys(64);
	struct ax_vq_buf b = { p, 8, true };
	static int ck[70000];
	/* 70000 > 65536 so avail->idx and used->idx (u16) wrap, and ring slots wrap many times */
	for (int i = 0; i < 70000; i++) {
		if (ax_vq_add(vq, &b, 1, &ck[i]) != 0) { CHECK(!"add failed in wrap loop"); break; }
		ax_vq_kick(vq);
		struct fvd_req r;
		if (fvd_take(&dev, &r) != 0 || !r.chain_ok) { CHECK(!"device saw no chain"); break; }
		fvd_complete(&dev, &r, 8);
		if (!got(&ck[i], 8)) { CHECK(!"cookie/len mismatch"); break; }
	}
	CHECK(ax_vq_free_descs(vq) == 8);
	CHECK(fvd_avail_idx(&dev) == (uint16_t)70000);
	CHECK(dev.used_idx == (uint16_t)70000);
	/* batches of 3 in flight that straddle the index wrap point again */
	for (int round = 0; round < 3000; round++) {
		struct fvd_req r[3]; int k[3];
		for (int j = 0; j < 3; j++) ax_vq_add(vq, &b, 1, &k[j]);
		ax_vq_kick(vq);
		for (int j = 0; j < 3; j++) { fvd_take(&dev, &r[j]); fvd_complete(&dev, &r[j], 1); }
		for (int j = 0; j < 3; j++) if (!got(&k[j], 1)) { CHECK(!"batch order"); round = 99999; break; }
	}
	CHECK(ax_vq_free_descs(vq) == 8);
	CHECK(!ax_vq_poisoned(vq));
	done();
}

static void t_no_notify(void)
{
	if (setup("NO_NOTIFY suppresses kick", 4)) return;
	uint64_t p = bufphys(64);
	struct ax_vq_buf b = { p, 8, false };
	int a, c;
	ax_vq_add(vq, &b, 1, &a);
	ax_vq_kick(vq);
	CHECK(dev.notifies == 1);
	fvd_set_no_notify(&dev, 1);
	ax_vq_add(vq, &b, 1, &c);
	ax_vq_kick(vq);
	CHECK(dev.notifies == 1);                         /* suppressed ... */
	CHECK(fvd_avail_idx(&dev) == 2);                  /* ... but the buffer is still published */
	fvd_set_no_notify(&dev, 0);
	ax_vq_kick(vq);
	CHECK(dev.notifies == 2);
	done();
}

int main(void)
{
	fake_phys_no_core();
	t_single(); t_chain(); t_chain_limits(); t_exhaust_reuse(); t_wrap();
	t_no_notify();
	printf("AXV-TEST virtqueue: %s\n", fails ? "FAIL" : "ALL PASS");
	fflush(stdout);
	_exit(fails ? 1 : 0);
}
