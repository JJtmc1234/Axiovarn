/* SPDX-License-Identifier: MIT */
/* HOST-TESTED (not QEMU): virtqueue.c against forged device input, with an honest control for
 * every forged case. Poison contract (agents/L11/T032-API-DECISIONS.md): -EPROTO, nothing
 * consumed, queue poisoned, later get/add return -EIO, *cookie untouched.
 * No assert/abort: failures print AXV-TEST FAIL and the process exits 1. */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <ax/dma.h>
#include <ax/virtio.h>
#include "../../../kernel/drivers/virtio/virtqueue.h"
#include "fake_vdev.h"
#include "../dma/fake_phys.h"

#define E_IO 5
#define E_AGAIN 11
#define E_INVAL 22
#define E_NOSPC 28
#define E_PROTO 71
static int fails, case_fail;
static const char *cur;
#define CHECK(c) do { if (!(c)) { printf("AXV-TEST vq_forged: FAIL %s %s:%d %s\n", cur, __FILE__, __LINE__, #c); case_fail++; } } while (0)

static void *t_dma_alloc(void *c, usize s, usize a, u64 *ph) { (void)c; uint64_t p = 0; void *v = ax_dma_alloc_flags(s, a, AX_DMA_32BIT, &p); *ph = p; return v; }
static void t_dma_free(void *c, void *v, usize s) { (void)c; ax_dma_free(v, s); }
static void t_barrier(void *c, int k) { (void)c; (void)k; __sync_synchronize(); }
static const struct ax_virtio_ops ops = { .dma_alloc = t_dma_alloc, .dma_free = t_dma_free, .barrier = t_barrier };

static struct fvd dev;
static struct ax_virtqueue *vq;
static void on_notify(void *c, u16 i) { (void)i; fvd_notify(c); }

static int setup(const char *name, u16 qs)
{
    cur = name; case_fail = 0;
    fake_phys_reset(0x100000, 512);
    memset(&dev, 0, sizeof dev);
    if (ax_vq_create(&vq, &ops, 0, qs, on_notify, &dev) != 0) { printf("AXV-TEST vq_forged: FAIL %s create\n", name); fails++; return -1; }
    u64 d, a, u; ax_vq_ring_phys(vq, &d, &a, &u);
    fvd_attach(&dev, qs, d, a, u);
    return 0;
}
static void finish(void)
{
    ax_vq_destroy(vq, true); vq = NULL;     /* these cases end with a quiesced device */
    printf("AXV-TEST vq_forged: %s %s\n", case_fail ? "FAIL" : "PASS", cur);
    if (case_fail) fails++;
}
static struct ax_vq_buf wbuf(u32 len) { struct ax_vq_buf b = { 0x1000, len, true }; return b; }

/* queue one writable request, take it on the device side, return the request */
static int post(void *cookie, struct fvd_req *r, u32 len)
{
    struct ax_vq_buf b = wbuf(len);
    if (ax_vq_add(vq, &b, 1, cookie) != 0) return -1;
    ax_vq_kick(vq);
    return fvd_take(&dev, r);
}

static void expect_poisoned_after(unsigned free_before)
{
    void *c = (void *)0x1234; u32 l = 77;
    CHECK(ax_vq_poisoned(vq));
    CHECK(ax_vq_free_descs(vq) == free_before);     /* nothing consumed */
    CHECK(ax_vq_get(vq, &c, &l) == -E_IO);
    CHECK(c == (void *)0x1234 && l == 77);          /* untouched */
    struct ax_vq_buf b = wbuf(8);
    int x;
    CHECK(ax_vq_add(vq, &b, 1, &x) == -E_IO);
}

static void t_honest_control(void)
{
    if (setup("control: honest completion", 8)) return;
    int ck = 1; struct fvd_req r; void *c = NULL; u32 l = 0;
    CHECK(post(&ck, &r, 64) == 0);
    CHECK(ax_vq_get(vq, &c, &l) == -E_AGAIN);
    fvd_complete(&dev, &r, 64);
    CHECK(ax_vq_get(vq, &c, &l) == 0 && c == &ck && l == 64);
    CHECK(!ax_vq_poisoned(vq) && ax_vq_free_descs(vq) == 8);
    finish();
}
static void t_bad_id_range(void)
{
    if (setup("forged id out of range", 8)) return;
    int ck = 1; struct fvd_req r; void *c = (void *)0x1234; u32 l = 77;
    CHECK(post(&ck, &r, 64) == 0);
    fvd_push_raw(&dev, 8, 4);                       /* id == queue size */
    CHECK(ax_vq_get(vq, &c, &l) == -E_PROTO);
    expect_poisoned_after(7);
    finish();
}
static void t_bad_id_not_inflight(void)
{
    if (setup("forged id not in flight", 8)) return;
    int ck = 1; struct fvd_req r;
    CHECK(post(&ck, &r, 64) == 0);
    fvd_push_raw(&dev, (r.head + 3) & 7, 4);        /* a descriptor we never submitted */
    void *c = (void *)0x1234; u32 l = 77;
    CHECK(ax_vq_get(vq, &c, &l) == -E_PROTO);
    expect_poisoned_after(7);
    finish();
}
static void t_double_completion(void)
{
    if (setup("duplicate completion of the same id", 8)) return;
    int ck = 1; struct fvd_req r; void *c = NULL; u32 l = 0;
    CHECK(post(&ck, &r, 64) == 0);
    fvd_complete(&dev, &r, 8);
    CHECK(ax_vq_get(vq, &c, &l) == 0 && c == &ck);  /* first one is honest */
    fvd_complete(&dev, &r, 8);                      /* same id again */
    CHECK(ax_vq_get(vq, &c, &l) == -E_PROTO);
    expect_poisoned_after(8);
    finish();
}
static void t_len_over(void)
{
    if (setup("forged len over writable bytes", 8)) return;
    int ck = 1; struct fvd_req r; void *c = (void *)0x1234; u32 l = 77;
    CHECK(post(&ck, &r, 64) == 0);
    fvd_complete(&dev, &r, 65);                     /* one byte more than writable */
    CHECK(ax_vq_get(vq, &c, &l) == -E_PROTO);
    expect_poisoned_after(7);
    finish();
}
static void t_len_exact_control(void)
{
    if (setup("control: len == writable bytes is fine", 8)) return;
    int ck = 1; struct fvd_req r; void *c = NULL; u32 l = 0;
    CHECK(post(&ck, &r, 64) == 0);
    fvd_complete(&dev, &r, 64);
    CHECK(ax_vq_get(vq, &c, &l) == 0 && l == 64 && !ax_vq_poisoned(vq));
    finish();
}
static void t_idx_runahead(void)
{
    if (setup("forged used idx runs ahead of queue size", 8)) return;
    int ck = 1; struct fvd_req r;
    CHECK(post(&ck, &r, 64) == 0);
    u64 d, a, u; ax_vq_ring_phys(vq, &d, &a, &u);
    u16 *used = fake_phys_phys_to_host(u);
    used[1] = 9;                                    /* 9 completions pending in an 8 slot ring */
    void *c = (void *)0x1234; u32 l = 77;
    CHECK(ax_vq_get(vq, &c, &l) == -E_PROTO);
    expect_poisoned_after(7);
    finish();
}
static void t_idx_full_control(void)
{
    if (setup("control: 8 completions pending in 8 slots is legal", 8)) return;
    int ck[8]; struct fvd_req r[8]; void *c; u32 l; int n = 0;
    for (int i = 0; i < 8; i++) CHECK(post(&ck[i], &r[i], 16) == 0);
    for (int i = 0; i < 8; i++) fvd_complete(&dev, &r[i], 16);
    while (ax_vq_get(vq, &c, &l) == 0) n++;
    CHECK(n == 8 && !ax_vq_poisoned(vq) && ax_vq_free_descs(vq) == 8);
    finish();
}
static void t_poison_by_transport(void)
{
    if (setup("transport poison (failed reset)", 8)) return;
    ax_vq_poison(vq);
    expect_poisoned_after(8);
    finish();
}
/* destroy(vq, quiesced): memory is returned iff quiesced, whatever the poison state. */
static void destroy_case(const char *name, bool poison, bool quiesced)
{
    if (setup(name, 8)) return;
    if (poison) ax_vq_poison(vq);
    size_t before = fake_phys_free_pages();
    ax_vq_destroy(vq, quiesced); vq = NULL;
    if (quiesced) CHECK(fake_phys_free_pages() > before);
    else CHECK(fake_phys_free_pages() == before);
    printf("AXV-TEST vq_forged: %s %s\n", case_fail ? "FAIL" : "PASS", cur);
    if (case_fail) fails++;
}
static void t_destroy_matrix(void)
{
    destroy_case("destroy poisoned + quiesced frees rings", true, true);
    destroy_case("destroy poisoned + NOT quiesced leaks rings", true, false);
    destroy_case("control: destroy clean + quiesced frees rings", false, true);
    destroy_case("control: destroy clean + NOT quiesced leaks rings", false, false);
}
static void t_add_args(void)
{
    if (setup("add: argument and capacity errors", 4)) return;
    struct ax_vq_buf b[5]; for (int i = 0; i < 5; i++) b[i] = wbuf(8);
    int x;
    CHECK(ax_vq_add(vq, b, 0, &x) == -E_INVAL);
    CHECK(ax_vq_add(vq, b, 5, &x) == -E_INVAL);     /* > queue size */
    CHECK(ax_vq_add(vq, b, 1, NULL) == -E_INVAL);
    b[0].len = 0; CHECK(ax_vq_add(vq, b, 1, &x) == -E_INVAL); b[0].len = 8;
    b[0].phys = 0; CHECK(ax_vq_add(vq, b, 1, &x) == -E_INVAL); b[0].phys = 0x1000;
    CHECK(ax_vq_add(vq, b, 3, &x) == 0);
    CHECK(ax_vq_add(vq, b, 2, &x) == -E_NOSPC && ax_vq_free_descs(vq) == 1);
    finish();
}

int main(void)
{
    fake_phys_no_core();
    t_honest_control(); t_bad_id_range(); t_bad_id_not_inflight(); t_double_completion();
    t_len_over(); t_len_exact_control(); t_idx_runahead(); t_idx_full_control();
    t_poison_by_transport(); t_destroy_matrix(); t_add_args();
    printf(fails ? "AXV-TEST vq_forged: %d FAILED\n" : "AXV-TEST vq_forged: ALL PASS\n", fails);
    return fails ? 1 : 0;
}
