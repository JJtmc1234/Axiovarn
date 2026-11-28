/* SPDX-License-Identifier: MIT */
/* MOCK TEST: xhci_port.c (root port reset + enumeration) against a software model, NOT hardware.
 * The mock models PORTSC (RW1C change bits, PED disables on write-1, PR completes after fake time),
 * a scripted command ring (Enable Slot / Address Device / Evaluate Context / Disable Slot) and EP0 control
 * transfers that DMA a scripted device descriptor. It is independent of W08's fake controller and of
 * W05/W06's real code: it replaces W05's accessors and W06's ring layer with scripted stand-ins.
 * Build/run: tests/host/usb/run.sh. Mutants: tests/host/usb/mutate.sh. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <stdint.h>
#define _GNU_SOURCE
#include <signal.h>
#include <ucontext.h>
#include <unistd.h>
#include <ax/types.h>
#include <ax/log.h>
#include <ax/dma.h>
#include <ax/xhci.h>
#include "xhci_core.h"
#include "xhci_ring.h"

/* No core dumps ever (a dump pops a notification on the desktop). nodump.h: prctl(PR_SET_DUMPABLE,0) and
 * RLIMIT_CORE=0 from a constructor, before main. On top of that, crash signals become exit 99 with one line
 * naming the signal, the faulting address and the instruction pointer, so a broken mutant is reported, not dumped. */
#include "../random/nodump.h"
static void put_hex(char *d, unsigned long v) { int i; for (i = 15; i >= 0; i--) { *d++ = "0123456789abcdef"[(v >> (i * 4)) & 15]; } *d = 0; }
static void crash_exit(int sig, siginfo_t *si, void *uc_)
{
	ucontext_t *uc = uc_; char m[96] = "CRASH sig=  addr=0x"; char h[17]; unsigned long rip = 0;
#ifdef REG_RIP
	rip = (unsigned long)uc->uc_mcontext.gregs[REG_RIP];
#endif
	m[10] = (char)('0' + sig / 10); m[11] = (char)('0' + sig % 10);
	put_hex(h, (unsigned long)si->si_addr);
	{ size_t n = strlen(m); memcpy(m + n, h, 16); n += 16; memcpy(m + n, " rip=0x", 7); n += 7; put_hex(h, rip); memcpy(m + n, h, 16); n += 16; m[n++] = '\n'; (void)!write(1, m, n); }
	_exit(99);
}
static void __attribute__((constructor)) crash_handlers(void)
{
	int sigs[] = { SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL }; unsigned k; struct sigaction sa;
	memset(&sa, 0, sizeof sa); sa.sa_sigaction = crash_exit; sa.sa_flags = SA_SIGINFO; sigemptyset(&sa.sa_mask);
	for (k = 0; k < sizeof sigs / sizeof sigs[0]; k++) sigaction(sigs[k], &sa, NULL);
}

static int n_pass, n_fail;
#define CHECK(c) do { if (c) n_pass++; else { n_fail++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_EQ(a, b) do { unsigned long long _a = (a), _b = (b); if (_a == _b) n_pass++; else { n_fail++; \
	printf("  FAIL %s:%d: %s == %s (got %llu, want %llu)\n", __FILE__, __LINE__, #a, #b, _a, _b); } } while (0)

/* ------------------------------------------------------------------ log capture */
static int n_warn, n_info;
static char last_warn[256];
void ax_log(int level, const char *fmt, ...)
{
	va_list ap; char buf[256];
	va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
	if (level == AX_LOG_WARN || level == AX_LOG_ERR) { n_warn++; snprintf(last_warn, sizeof last_warn, "%s", buf); }
	else n_info++;
	if (getenv("XHCI_TEST_VERBOSE")) printf("    log[%d] %s", level, buf);
}
void ax_panic(const char *fmt, ...) { (void)fmt; abort(); }
const char *xhci_cc_name(u32 cc) { (void)cc; return "mock"; }

/* ------------------------------------------------------------------ DMA mock */
static int live_dma;
void *ax_dma_alloc(size_t size, size_t align, uint64_t *phys)
{
	size_t sz = (size + 63) & ~(size_t)63; void *p;
	if (align < 64) align = 64;
	p = aligned_alloc(align, (sz + align - 1) & ~(align - 1));
	if (!p) return NULL;
	memset(p, 0, sz); live_dma++; *phys = (uint64_t)(uintptr_t)p; return p;
}
void ax_dma_free(void *v, size_t size) { (void)size; free(v); live_dma--; }

/* ------------------------------------------------------------------ PORTSC model */
#define PORTSC_CCS (1u << 0)
#define PORTSC_PED (1u << 1)
#define PORTSC_PR  (1u << 4)
#define PORTSC_PP  (1u << 9)
#define PORTSC_PRC (1u << 21)
#define PORTSC_CHANGE 0x00FE0000u
enum { PR_OK, PR_NEVER, PR_FAIL, PR_NOPED, PR_BADPLS };
struct mport {
	int ccs, ped, pp, pls, resetting, mode;
	u32 speed_attached, speed_after, changes;
	u64 done_at;
	u8 desc[18];
	int avail;            /* bytes of descriptor the device delivers */
	int data_cc, status_cc; /* forced completion codes, 0 = natural */
	int wrong_trb, resid_override;          /* events report a TRB we did not enqueue */
};
#define MAXP 40
static struct mport P[MAXP];
static u64 now_us;
static long reads, disable_writes, pr_writes, nxfer;
#define RESET_US 50000

static void settle(struct mport *p)
{
	if (p->resetting && p->mode != PR_NEVER && now_us >= p->done_at) {
		p->resetting = 0; p->changes |= PORTSC_PRC;
		if (p->mode == PR_OK) { p->ped = 1; p->pls = 0; }
		else if (p->mode == PR_NOPED) { p->ped = 0; p->pls = 0; }      /* enabled bit missing, link looks fine */
		else if (p->mode == PR_BADPLS) { p->ped = 1; p->pls = 5; }     /* enabled, but link not in U0 */
		else { p->ped = 0; p->pls = 4; }
	}
}
u32 xhci_portsc_off(struct ax_xhci *x, int i) { (void)x; return 0x400u + 0x10u * (unsigned)i; }
u32 xhci_portsc_rd(struct ax_xhci *x, int i)
{
	struct mport *p = &P[i]; u32 v;
	(void)x;
	if (++reads > 400000) { printf("RUNAWAY: PORTSC polled without bound\n"); exit(3); }
	now_us += 1; settle(p);
	v = (p->ccs ? PORTSC_CCS : 0) | (p->ped ? PORTSC_PED : 0) | (p->resetting ? PORTSC_PR : 0) |
	    ((u32)p->pls << 5) | (p->pp ? PORTSC_PP : 0) | ((p->ccs ? p->speed_attached : 0) << 10) | p->changes;
	return v;
}
void xhci_portsc_update(struct ax_xhci *x, int i, u32 set, u32 ack)
{
	struct mport *p = &P[i]; (void)x;
	settle(p);
	if ((set | ack) & PORTSC_PED) { p->ped = 0; disable_writes++; }  /* write-1 disables the port, as real hardware */
	if (set & PORTSC_PP) p->pp = 1;
	if ((set & PORTSC_PR) || (set & (1u << 31))) {
		pr_writes++;
		if (p->ccs) { p->resetting = 1; p->done_at = now_us + RESET_US; p->speed_attached = p->speed_after; }
	}
	p->changes &= ~(ack & PORTSC_CHANGE);
}
bool xhci_wait32(struct ax_xhci *x, u32 off, u32 mask, u32 val, u32 timeout_us)
{
	int i = (int)((off - 0x400u) / 0x10u); u32 t;
	for (t = 0; t <= timeout_us; t += 100) {
		if ((xhci_portsc_rd(x, i) & mask) == val) return true;
		xhci_delay_us(x, 100);
	}
	return false;
}
void xhci_delay_us(struct ax_xhci *x, u32 us) { (void)x; now_us += us; }
u32 xhci_rd32(struct ax_xhci *x, u32 off) { (void)x; (void)off; return 0; }
void xhci_wr32(struct ax_xhci *x, u32 off, u32 v) { (void)x; (void)off; (void)v; }

/* ------------------------------------------------------------------ ring + command mock */
struct trbrec { u64 param; u32 status, control; };
struct xhci_ring { struct trbrec t[16]; int n, done, reclaims; };
static int live_rings;
struct xhci_ring *xhci_ring_new(struct ax_xhci *x, u32 n) { (void)x; (void)n; live_rings++; return calloc(1, sizeof(struct xhci_ring)); }
void xhci_ring_free(struct ax_xhci *x, struct xhci_ring *r) { (void)x; free(r); live_rings--; }
u64 xhci_ring_phys(const struct xhci_ring *r) { return (u64)(uintptr_t)&r->t[0]; }
void xhci_ring_reclaim(struct xhci_ring *r) { r->reclaims++; }
int xhci_ring_enqueue(struct xhci_ring *r, u64 param, u32 status, u32 control, u64 *phys)
{
	if (r->n >= 16) return XHCI_E_FULL;
	r->t[r->n] = (struct trbrec){ param, status, control & ~1u };
	if (phys) *phys = (u64)(uintptr_t)&r->t[r->n];
	r->n++; return 0;
}

static int ncmd[32], cmd_cc[32], cmd_timeout[32];
static int force_slot = -1, next_slot, ndisable, last_disabled, dcbaa_zero_at_disable;
struct addr_rec { u8 slot; u32 flags, s0, s1, e0, e1, e2, e3, e4; u64 ring; u64 dcbaa; };
static struct addr_rec addr[16]; static int naddr;
static struct xhci_ring *slot_ring[256]; static int slot_port[256];
struct ev { u8 cc; u32 residual; u64 trb; };
static struct ev evq[8]; static int ev_h, ev_t;
static int xfer_timeout;
static struct ax_xhci X;
static u64 DCBAA[256];

int xhci_cmd_submit(struct ax_xhci *x, u64 param, u32 status, u32 control, struct xhci_cmd_result *res, u32 timeout_ms)
{
	u32 type = (control >> 10) & 0x3f; u8 slot = (u8)(control >> 24);
	(void)status; (void)timeout_ms; memset(res, 0, sizeof *res);
	ncmd[type]++;
	if (cmd_timeout[type]) return XHCI_E_TIMEOUT;
	if (type == XHCI_CMD_DISABLE_SLOT) { ndisable++; last_disabled = slot; dcbaa_zero_at_disable = x->dcbaa[slot] == 0; }
	if (type == XHCI_CMD_ADDRESS_DEV || type == XHCI_CMD_EVAL_CTX) {
		u32 cs = x->ctx_size; volatile u32 *c = (volatile u32 *)(uintptr_t)param;
		volatile u32 *sl = c + cs / 4, *ep = c + 2 * cs / 4;
		if (type == XHCI_CMD_ADDRESS_DEV) {
			struct addr_rec *a = &addr[naddr++];
			a->slot = slot; a->flags = c[1]; a->s0 = sl[0]; a->s1 = sl[1];
			a->e0 = ep[0]; a->e1 = ep[1]; a->e2 = ep[2]; a->e3 = ep[3]; a->e4 = ep[4];
			a->ring = ((u64)ep[3] << 32) | ep[2]; a->dcbaa = x->dcbaa[slot];
			slot_ring[slot] = (struct xhci_ring *)(uintptr_t)(a->ring & ~1ull);
			slot_port[slot] = (int)(sl[1] >> 16) - 1;
		} else {
			addr[naddr - 1].e1 = ep[1];   /* record the updated max packet size */
			addr[naddr - 1].flags |= 0x100 | c[1];
		}
	}
	res->cc = cmd_cc[type] ? (u8)cmd_cc[type] : 1;
	if (type == XHCI_CMD_ENABLE_SLOT && res->cc == 1) res->slot_id = (u8)(force_slot >= 0 ? force_slot : ++next_slot);
	if (res->cc == 1) return 0;
	return res->cc == 9 ? XHCI_E_NOSLOTS : XHCI_E_CC;
}

void xhci_ring_doorbell(struct ax_xhci *x, u8 slot, u32 target)
{
	struct xhci_ring *r = slot_ring[slot]; struct mport *p = (slot_port[slot] >= 0 && slot_port[slot] < MAXP) ? &P[slot_port[slot]] : NULL;
	u32 len = 0; u64 buf = 0, t_data = 0, t_status = 0; int i, got;
	(void)x; (void)target;
	/* The driver rang a doorbell for a slot whose Address Device context did not name a valid ring/port
	 * (e.g. a mutant that built the context wrongly): that is a driver bug, not a reason for the mock to crash. */
	if (!r || !p) { CHECK(!"doorbell for a slot without a valid EP0 ring in its input context"); return; }
	for (i = r->done; i < r->n; i++) {
		u32 type = (r->t[i].control >> 10) & 0x3f;
		if (type == XHCI_TRB_SETUP) len = (u32)(r->t[i].param >> 48);
		if (type == XHCI_TRB_DATA) { buf = r->t[i].param; t_data = (u64)(uintptr_t)&r->t[i]; }
		if (type == XHCI_TRB_STATUS) t_status = (u64)(uintptr_t)&r->t[i];
	}
	r->done = r->n; nxfer++;
	if (p->wrong_trb) { t_data += 0x1000; t_status += 0x1000; }
	got = p->avail < (int)len ? p->avail : (int)len;
	/* A reused DMA buffer holds stale bytes: pre-fill with the complete descriptor so only the residual/length
	 * (never the buffer contents) can reveal that the device sent less. */
	memcpy((void *)(uintptr_t)buf, p->desc, len < 18 ? len : 18);
	memcpy((void *)(uintptr_t)buf, p->desc, (size_t)got);
	{
		u8 dcc = p->data_cc ? (u8)p->data_cc : (got < (int)len ? XHCI_CC_SHORT_PACKET : 1);
		evq[ev_t++ & 7] = (struct ev){ dcc, p->resid_override ? 1000u : len - (u32)got, t_data };
		if (dcc == 1 || dcc == XHCI_CC_SHORT_PACKET)
			evq[ev_t++ & 7] = (struct ev){ p->status_cc ? (u8)p->status_cc : 1, 0, t_status };
	}
}
int xhci_xfer_wait(struct ax_xhci *x, u8 slot, u8 dci, struct xhci_xfer_result *res, u32 timeout_ms)
{
	(void)x; (void)timeout_ms;
	if (xfer_timeout || ev_h == ev_t) return XHCI_E_TIMEOUT;
	{ struct ev *e = &evq[ev_h++ & 7]; res->cc = e->cc; res->slot = slot; res->dci = dci; res->residual = e->residual; res->trb_phys = e->trb; }
	return 0;
}

/* ------------------------------------------------------------------ world setup */
static const u8 DESC_KBD[18] = { 18, 1, 0x00, 0x02, 0, 0, 0, 64, 0x6d, 0x04, 0x2b, 0xc5, 0x10, 0x03, 1, 2, 0, 1 };
static void world(int nports, u32 ctx_size)
{
	int i;
	memset(P, 0, sizeof P); memset(ncmd, 0, sizeof ncmd); memset(cmd_cc, 0, sizeof cmd_cc);
	memset(cmd_timeout, 0, sizeof cmd_timeout); memset(addr, 0, sizeof addr); memset(slot_ring, 0, sizeof slot_ring);
	memset(DCBAA, 0, sizeof DCBAA);
	naddr = next_slot = ndisable = last_disabled = ev_h = ev_t = xfer_timeout = 0; force_slot = -1;
	live_dma = live_rings = 0;   /* resources kept by a previous scenario's good devices are not this scenario's */
	now_us = 0; reads = disable_writes = pr_writes = nxfer = 0; n_warn = n_info = 0; last_warn[0] = 0;
	memset(&X, 0, sizeof X);
	X.max_ports = (u8)nports; X.max_slots = X.max_slots_en = 8; X.ctx_size = ctx_size; X.ctx64 = ctx_size == 64;
	X.dcbaa = DCBAA;
	for (i = 0; i < MAXP; i++) { P[i].pp = 1; P[i].mode = PR_OK; }
}
static void attach(int i, u32 speed, const u8 *desc)
{
	P[i].ccs = 1; P[i].speed_attached = P[i].speed_after = speed; P[i].changes = (1u << 17);   /* CSC */
	memcpy(P[i].desc, desc, 18); P[i].avail = 18;
}
static void run(void) { xhci_enumerate_ports(&X); }

#define SUITE(name) printf("MOCK TEST %s (software model, not hardware)\n", name)

static void t_no_device(void)
{
	struct ax_usb_devinfo d;
	SUITE("no device attached"); world(4, 32); run();
	CHECK_EQ(ax_xhci_port_count(), 4);
	CHECK_EQ(ncmd[XHCI_CMD_ENABLE_SLOT], 0); CHECK_EQ(pr_writes, 0);
	CHECK_EQ(ax_xhci_dev_info(0, &d), -2); CHECK_EQ(ax_xhci_dev_info(3, &d), -2);
	CHECK_EQ(ax_xhci_dev_info(4, &d), -1); CHECK_EQ(ax_xhci_dev_info(-1, &d), -1); CHECK_EQ(ax_xhci_dev_info(0, NULL), -1);
	CHECK_EQ(n_warn, 0); CHECK_EQ(live_dma, 0); CHECK_EQ(live_rings, 0);
}

static void t_good(u32 cs)
{
	struct ax_usb_devinfo d; struct addr_rec *a;
	printf("MOCK TEST good HS device, %u-byte contexts (software model, not hardware)\n", cs);
	world(2, cs); attach(1, 3, DESC_KBD); run();
	CHECK_EQ(ax_xhci_dev_info(0, &d), -2);
	CHECK_EQ(ax_xhci_dev_info(1, &d), 0);
	CHECK_EQ(d.port, 2); CHECK_EQ(d.slot_id, 1); CHECK_EQ(d.speed, 3); CHECK_EQ(d.vendor, 0x046d); CHECK_EQ(d.product, 0xc52b);
	CHECK_EQ(d.dev_class, 0); CHECK_EQ(d.max_packet0, 64); CHECK(d.valid);
	CHECK_EQ(ncmd[XHCI_CMD_ENABLE_SLOT], 1); CHECK_EQ(ncmd[XHCI_CMD_ADDRESS_DEV], 1);
	CHECK_EQ(ncmd[XHCI_CMD_EVAL_CTX], 0); CHECK_EQ(ndisable, 0);
	CHECK_EQ(disable_writes, 0); CHECK_EQ(n_warn, 0);
	CHECK_EQ(P[1].changes, 0); CHECK_EQ(pr_writes, 1);            /* stale CSC and PRC acked, one reset */
	CHECK_EQ(naddr, 1); a = &addr[0];
	CHECK_EQ(a->slot, 1); CHECK_EQ(a->flags, 3);                 /* add slot + EP0 */
	CHECK_EQ(a->s0, (3u << 20) | (1u << 27));                    /* speed HS, 1 context entry, route 0 */
	CHECK_EQ(a->s1 >> 16, 2);                                    /* root hub port, 1-based */
	CHECK_EQ((a->e1 >> 3) & 7, 4); CHECK_EQ((a->e1 >> 1) & 3, 3); CHECK_EQ(a->e1 >> 16, 64);   /* control, CErr 3, mps 64 */
	CHECK_EQ(a->ring & 1, 1);                                    /* DCS = 1 */
	CHECK_EQ(a->e4 & 0xffff, 8);
	CHECK(a->dcbaa != 0);                                        /* DCBAA[slot] set before Address Device */
	CHECK_EQ(live_dma, 1); CHECK_EQ(live_rings, 1);              /* only the output context and EP0 ring stay */
	CHECK(slot_ring[1] != NULL);
	if (slot_ring[1]) CHECK_EQ(slot_ring[1]->reclaims, 2);
}

static void t_reset_fail(void)
{
	struct ax_usb_devinfo d;
	SUITE("reset never completes"); world(1, 32); attach(0, 3, DESC_KBD); P[0].mode = PR_NEVER; run();
	CHECK_EQ(ncmd[XHCI_CMD_ENABLE_SLOT], 0); CHECK_EQ(n_warn, 1); CHECK_EQ(ax_xhci_dev_info(0, &d), -2);
	CHECK(now_us < 2000000);   /* bounded: ~500 ms of fake time, not forever */
	CHECK_EQ(live_dma, 0); CHECK_EQ(live_rings, 0);

	SUITE("reset completes but port not enabled / link not U0");
	{
		int modes[3] = { PR_FAIL, PR_NOPED, PR_BADPLS }, k;
		for (k = 0; k < 3; k++) {
			world(1, 32); attach(0, 3, DESC_KBD); P[0].mode = modes[k]; run();
			CHECK_EQ(ncmd[XHCI_CMD_ENABLE_SLOT], 0); CHECK_EQ(n_warn, 1); CHECK_EQ(ax_xhci_dev_info(0, &d), -2);
		}
	}
}

static void t_bad_speed(void)
{
	u32 s;
	for (s = 0; s <= 6; s += 6) {
		struct ax_usb_devinfo d;
		printf("MOCK TEST bad speed id %u after reset (software model, not hardware)\n", s);
		world(1, 32); attach(0, 3, DESC_KBD); P[0].speed_after = s; run();
		CHECK_EQ(ncmd[XHCI_CMD_ENABLE_SLOT], 0); CHECK_EQ(n_warn, 1); CHECK_EQ(ax_xhci_dev_info(0, &d), -2);
	}
}

static void t_enable_slot_fail(void)
{
	struct ax_usb_devinfo d;
	SUITE("Enable Slot fails (cc 9, timeout)"); world(1, 32); attach(0, 3, DESC_KBD); cmd_cc[XHCI_CMD_ENABLE_SLOT] = 9; run();
	CHECK_EQ(n_warn, 1); CHECK_EQ(ncmd[XHCI_CMD_ADDRESS_DEV], 0); CHECK_EQ(ndisable, 0); CHECK_EQ(ax_xhci_dev_info(0, &d), -2);
	world(1, 32); attach(0, 3, DESC_KBD); cmd_timeout[XHCI_CMD_ENABLE_SLOT] = 1; run();
	CHECK_EQ(n_warn, 1); CHECK_EQ(ncmd[XHCI_CMD_ADDRESS_DEV], 0); CHECK_EQ(ax_xhci_dev_info(0, &d), -2);

	SUITE("Enable Slot returns slot id 0 and id above MaxSlotsEn");
	world(1, 32); attach(0, 3, DESC_KBD); force_slot = 0; run();
	CHECK_EQ(n_warn, 1); CHECK_EQ(ncmd[XHCI_CMD_ADDRESS_DEV], 0); CHECK_EQ(ndisable, 0); CHECK_EQ(ax_xhci_dev_info(0, &d), -2);
	world(1, 32); attach(0, 3, DESC_KBD); force_slot = 9; run();
	CHECK_EQ(n_warn, 1); CHECK_EQ(ncmd[XHCI_CMD_ADDRESS_DEV], 0); CHECK_EQ(ndisable, 0); CHECK_EQ(DCBAA[9], 0);
	CHECK_EQ(live_dma, 0); CHECK_EQ(live_rings, 0);
}

static void t_address_fail(void)
{
	int ccs[2] = { 4, 19 }, k;
	for (k = 0; k < 2; k++) {
		struct ax_usb_devinfo d;
		printf("MOCK TEST Address Device fails, cc=%d (software model, not hardware)\n", ccs[k]);
		world(1, 32); attach(0, 3, DESC_KBD); cmd_cc[XHCI_CMD_ADDRESS_DEV] = ccs[k]; run();
		CHECK_EQ(n_warn, 1); CHECK_EQ(ndisable, 1); CHECK_EQ(last_disabled, 1); CHECK(dcbaa_zero_at_disable);
		CHECK_EQ(DCBAA[1], 0); CHECK_EQ(ax_xhci_dev_info(0, &d), -2);
		CHECK_EQ(live_dma, 0); CHECK_EQ(live_rings, 0);     /* nothing leaked on the error path */
	}
	SUITE("Address Device times out"); world(1, 32); attach(0, 3, DESC_KBD); cmd_timeout[XHCI_CMD_ADDRESS_DEV] = 1; run();
	CHECK_EQ(n_warn, 1); CHECK_EQ(live_dma, 0); CHECK_EQ(live_rings, 0);
}

static void t_short_desc(void)
{
	int avail[3] = { 4, 12, 17 }, k;
	for (k = 0; k < 3; k++) {
		struct ax_usb_devinfo d;
		printf("MOCK TEST short descriptor, device sends %d bytes (software model, not hardware)\n", avail[k]);
		world(1, 32); attach(0, 3, DESC_KBD); P[0].avail = avail[k]; run();
		CHECK_EQ(n_warn, 1); CHECK_EQ(ax_xhci_dev_info(0, &d), -2); CHECK_EQ(ndisable, 1);
		CHECK_EQ(nxfer, avail[k] < 8 ? 1 : 2);   /* a bad 8-byte header must stop before the 18-byte read */
		CHECK_EQ(live_dma, 0); CHECK_EQ(live_rings, 0);
	}
}

static void t_xfer_errors(void)
{
	struct ax_usb_devinfo d;
	SUITE("transfer errors: stall on data, error on status, timeout, wrong TRB");
	world(1, 32); attach(0, 3, DESC_KBD); P[0].data_cc = 6; run();
	CHECK_EQ(n_warn, 1); CHECK_EQ(ax_xhci_dev_info(0, &d), -2); CHECK_EQ(live_dma, 0); CHECK_EQ(live_rings, 0);
	world(1, 32); attach(0, 3, DESC_KBD); P[0].status_cc = 4; run();
	CHECK_EQ(n_warn, 1); CHECK_EQ(ax_xhci_dev_info(0, &d), -2); CHECK_EQ(live_dma, 0);
	world(1, 32); attach(0, 3, DESC_KBD); P[0].wrong_trb = 1; run();
	CHECK_EQ(n_warn, 1); CHECK_EQ(ax_xhci_dev_info(0, &d), -2); CHECK_EQ(ndisable, 1);
	world(1, 32); attach(0, 3, DESC_KBD); P[0].resid_override = 1; run();   /* residual larger than the request */
	CHECK_EQ(n_warn, 1); CHECK_EQ(ax_xhci_dev_info(0, &d), -2); CHECK_EQ(ndisable, 1);
	world(1, 32); attach(0, 3, DESC_KBD); xfer_timeout = 1; run();
	CHECK_EQ(n_warn, 1); CHECK_EQ(ax_xhci_dev_info(0, &d), -2); CHECK_EQ(ndisable, 1);
}

static void t_mps_update(void)
{
	struct ax_usb_devinfo d; u8 fs[18], ss[18], bad[18];
	memcpy(fs, DESC_KBD, 18); fs[7] = 16;     /* FS device with 16-byte EP0 packets */
	memcpy(ss, DESC_KBD, 18); ss[7] = 9;      /* SS: 2^9 */
	memcpy(bad, DESC_KBD, 18); bad[7] = 12;   /* invalid */
	SUITE("bMaxPacketSize0 handling"); world(3, 64);
	attach(0, 1, fs); attach(1, 4, ss); attach(2, 3, bad); run();
	CHECK_EQ(ax_xhci_dev_info(0, &d), 0); CHECK_EQ(d.max_packet0, 16);
	CHECK_EQ(ax_xhci_dev_info(1, &d), 0); CHECK_EQ(d.max_packet0, 9); CHECK_EQ(d.speed, 4);
	CHECK_EQ(ax_xhci_dev_info(2, &d), -2);
	CHECK_EQ(ncmd[XHCI_CMD_EVAL_CTX], 1);          /* only the FS device needed Evaluate Context */
	CHECK_EQ(addr[0].e1 >> 16, 16);
	CHECK_EQ(addr[1].e1 >> 16, 512);               /* SS default is already 512, no update */
	CHECK_EQ(n_warn, 1);
}

static void t_multi(void)
{
	struct ax_usb_devinfo d; u8 d2[18], ls[18];
	memcpy(ls, DESC_KBD, 18); ls[7] = 8;
	memcpy(d2, DESC_KBD, 18); d2[7] = 9; d2[8] = 0x34; d2[9] = 0x12; d2[10] = 0x78; d2[11] = 0x56; d2[4] = 9;
	SUITE("multiple ports, mixed outcomes"); world(6, 32);
	/* 0 empty, 1 good HS, 2 reset never completes, 3 good LS, 4 good SS, 5 empty */
	attach(1, 3, DESC_KBD); attach(2, 3, DESC_KBD); P[2].mode = PR_NEVER; attach(3, 2, ls); attach(4, 4, d2);
	cmd_cc[XHCI_CMD_ADDRESS_DEV] = 0; run();
	CHECK_EQ(ax_xhci_port_count(), 6);
	CHECK_EQ(ax_xhci_dev_info(0, &d), -2); CHECK_EQ(ax_xhci_dev_info(5, &d), -2); CHECK_EQ(ax_xhci_dev_info(2, &d), -2);
	CHECK_EQ(ax_xhci_dev_info(1, &d), 0); CHECK_EQ(d.slot_id, 1);
	CHECK_EQ(ax_xhci_dev_info(3, &d), 0); CHECK_EQ(d.slot_id, 2); CHECK_EQ(d.speed, 2);
	CHECK_EQ(ax_xhci_dev_info(4, &d), 0); CHECK_EQ(d.slot_id, 3); CHECK_EQ(d.vendor, 0x1234); CHECK_EQ(d.product, 0x5678); CHECK_EQ(d.dev_class, 9);
	CHECK_EQ(n_warn, 1);                    /* exactly one line, for the stuck port */
	CHECK_EQ(live_dma, 3); CHECK_EQ(live_rings, 3); CHECK_EQ(ncmd[XHCI_CMD_EVAL_CTX], 0);
	CHECK_EQ(addr[1].s1 >> 16, 4); CHECK_EQ(addr[2].s1 >> 16, 5);   /* root hub port numbers are per port */
	CHECK_EQ(disable_writes, 0);
}

static void t_port_cap(void)
{
	struct ax_usb_devinfo d;
	SUITE("more root ports than the table holds"); world(40, 32); run();
	CHECK_EQ(ax_xhci_port_count(), 32); CHECK_EQ(n_warn, 1);   /* one cap warning; ports 8.. are not modelled so must not be read */
	(void)d;
}

int main(void)
{
	t_no_device(); t_good(32); t_good(64); t_reset_fail(); t_bad_speed(); t_enable_slot_fail();
	t_address_fail(); t_short_desc(); t_xfer_errors(); t_mps_update(); t_multi(); t_port_cap();
	printf("MOCK TEST result: %d checks passed, %d failed\n", n_pass, n_fail);
	return n_fail ? 1 : 0;
}
