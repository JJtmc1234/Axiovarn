/* SPDX-License-Identifier: MIT */
/* MOCK: minimal xHCI controller model + DMA/heap/printk mocks for the ring-layer tests. NOT hardware. */
#include "ring_fake.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ax/dma.h>
#include "nodump.h"      /* no core dumps, fatal signals exit 99 (Archie rule) */

struct rfmem rfmem;
static int quiet = 1;
unsigned rf_printk_lines;
unsigned rf_printk_lines_get(void) { return rf_printk_lines; }
void rfmem_reset(void) { memset(&rfmem, 0, sizeof rfmem); rfmem.fail_after = -1; }

/* ---- memory mocks: phys == virtual address ---------------------------------------------------- */
struct blk { void *user, *orig; size_t size; struct blk *next; };
static struct blk *blks;

void *ax_dma_alloc_flags(size_t size, size_t align, uint32_t flags, uint64_t *phys_out)
{
	if (rfmem.fail_after == 0) return NULL;
	if (rfmem.fail_after > 0) rfmem.fail_after--;
	(void)align;
	void *orig = NULL;
	if (posix_memalign(&orig, 0x10000, 0x20000)) return NULL;
	memset(orig, 0, 0x20000);
	void *user = rfmem.force_cross ? (char *)orig + 0xFFC0 : orig;    /* 64-aligned but crosses the 64 KiB line */
	struct blk *b = malloc(sizeof *b);
	b->user = user; b->orig = orig; b->size = size; b->next = blks; blks = b;
	rfmem.allocs++; rfmem.live++; rfmem.last_flags = flags;
	*phys_out = (uint64_t)(uintptr_t)user;
	return user;
}
void *ax_dma_alloc(size_t size, size_t align, uint64_t *phys_out) { return ax_dma_alloc_flags(size, align, 0, phys_out); }
void ax_dma_free(void *virt, size_t size)
{
	if (!virt) return;
	for (struct blk **p = &blks; *p; p = &(*p)->next)
		if ((*p)->user == virt) {
			if ((*p)->size != size) { fprintf(stderr, "MOCK: ax_dma_free size mismatch\n"); abort(); }
			struct blk *b = *p; *p = b->next; free(b->orig); free(b);
			rfmem.frees++; rfmem.live--;
			return;
		}
	fprintf(stderr, "MOCK: ax_dma_free of unknown pointer\n"); abort();
}
void *ax_kzalloc(size_t n) { return calloc(1, n); }
void ax_kfree(void *p) { free(p); }

void printk(const char *fmt, ...)
{
	rf_printk_lines++;
	if (!quiet) { va_list ap; va_start(ap, fmt); vprintf(fmt, ap); va_end(ap); }
}

/* ---- the controller ----------------------------------------------------------------------------- */
struct rf *rf_new(void)
{
	struct rf *f = calloc(1, sizeof *f);
	f->slot_override = -1; f->next_slot = 1; f->now_us = 1000;
	return f;
}
void rf_free(struct rf *f) { free(f); }

void rf_attach(struct rf *f, struct ax_xhci *x)
{
	memset(x, 0, sizeof *x);
	x->op_off = 0x20; x->rt_off = 0x2000; x->db_off = 0x1000; x->max_slots = 8; x->ac64 = true;
	x->fake = f;
}

static void ev_load(struct rf *f)             /* learn the event ring from ERSTBA when it is first needed */
{
	if (f->ev || !f->erstba) return;
	const uint32_t *e = (const uint32_t *)(uintptr_t)f->erstba;
	f->ev = (struct xhci_trb *)(uintptr_t)(((uint64_t)e[1] << 32) | e[0]);
	f->ev_n = e[2] & 0xFFFF;
	f->prod = 0; f->pcs = 1;
}

int rf_post(struct rf *f, struct xhci_trb t)
{
	ev_load(f);
	if (!f->ev) return -1;
	uint32_t next = (f->prod + 1) % f->ev_n;
	uint64_t deq_idx = f->erdp ? ((f->erdp & ~0xFULL) - (uint64_t)(uintptr_t)f->ev) / 16 : 0;
	if (next == deq_idx) { f->n_ev_full++; return -1; }       /* never overwrite what the driver has not consumed */
	struct xhci_trb *p = &f->ev[f->prod];
	p->param_lo = t.param_lo; p->param_hi = t.param_hi; p->status = t.status;
	__sync_synchronize();
	p->control = (t.control & ~1u) | (uint32_t)f->pcs;
	f->prod = next;
	if (f->prod == 0) f->pcs ^= 1;
	f->n_ev_posted++;
	return 0;
}

void rf_release(struct rf *f)
{
	for (int i = 0; i < f->nheld; i++) rf_post(f, f->held[i]);
	f->nheld = 0;
}

static void complete(struct rf *f, uint64_t trb_addr, const struct xhci_trb *c)
{
	uint32_t type = XHCI_TRB_TYPE(c->control), slot = XHCI_TRB_SLOT(c->control);
	int cc = 1;
	if (f->script_cc_n > 0) { cc = f->script_cc; f->script_cc_n--; }
	if (type == XHCI_CMD_ENABLE_SLOT && cc == 1)
		slot = f->slot_override >= 0 ? (uint32_t)f->slot_override : f->next_slot++;
	struct xhci_trb e = { (uint32_t)trb_addr, (uint32_t)(trb_addr >> 32), (uint32_t)cc << 24,
			      XHCI_TRB_MK(XHCI_EV_CMD_COMPLETE, 0) | (slot << 24) };
	if (f->swallow_n > 0) { f->swallow_n--; return; }
	if (f->hold_n > 0 && f->nheld < 8) { f->hold_n--; f->held[f->nheld++] = e; return; }
	rf_post(f, e);
}

static void run_cmd_ring(struct rf *f)
{
	if (!f->cmd_armed) return;
	for (int guard = 0; guard < 4096; guard++) {
		volatile struct xhci_trb *t = (volatile struct xhci_trb *)(uintptr_t)f->cdeq;
		if ((int)(t->control & 1) != f->ccs) { f->n_cmd_stalls++; return; }   /* the controller sees no new TRB */
		uint32_t type = XHCI_TRB_TYPE(t->control);
		if (type == XHCI_TRB_LINK) {
			f->n_links++;
			if (t->control & XHCI_TRB_LINK_TC) { f->ccs ^= 1; f->n_toggles++; }
			f->cdeq = ((uint64_t)t->param_hi << 32) | t->param_lo;
			continue;
		}
		struct xhci_trb c = { t->param_lo, t->param_hi, t->status, t->control };
		uint64_t addr = f->cdeq;
		f->cdeq += 16;
		f->n_cmds++; f->last_cmd_type = type;
		complete(f, addr, &c);
	}
}

static void wlog(struct rf *f, uint32_t off, uint64_t v)
{
	if (f->nlog < RF_MAX_LOG) { f->log[f->nlog].off = off; f->log[f->nlog].val = v; f->nlog++; }
}

#define FX(x) ((struct rf *)(x)->fake)

u32 xhci_rd32(struct ax_xhci *x, u32 off)
{
	struct rf *f = FX(x);
	if (off == x->op_off + 0x18) return (u32)(f->crcr & ~0x7ULL) | (f->crr ? 8u : 0u);
	if (off == x->op_off + 0x1C) return (u32)(f->crcr >> 32);
	return 0;
}

void xhci_wr32(struct ax_xhci *x, u32 off, u32 v)
{
	struct rf *f = FX(x);
	wlog(f, off, v);
	if (off == x->rt_off + 0x28) { f->erstsz = v; return; }
	if (off == x->op_off + 0x18) { f->crcr = (f->crcr & ~0xFFFFFFFFULL) | v; return; }
	if (off == x->op_off + 0x1C) {
		f->crcr = (f->crcr & 0xFFFFFFFFULL) | ((uint64_t)v << 32);
		f->cdeq = f->crcr & ~0x3FULL; f->ccs = (int)(f->crcr & 1); f->cmd_armed = 1; return;
	}
	if (off == x->rt_off + 0x30) { f->erstba = (f->erstba & ~0xFFFFFFFFULL) | v; return; }
	if (off == x->rt_off + 0x34) { f->erstba = (f->erstba & 0xFFFFFFFFULL) | ((uint64_t)v << 32); return; }
	if (off == x->rt_off + 0x38) {
		f->erdp = (f->erdp & ~0xFFFFFFFFULL) | v;
		f->n_erdp_writes++;
		if (f->ev && !(v & 8)) f->n_erdp_no_ehb++;
		return;
	}
	if (off == x->rt_off + 0x3C) {
		f->erdp = (f->erdp & 0xFFFFFFFFULL) | ((uint64_t)v << 32);
		if (f->ev) {
			uint64_t p = f->erdp & ~0xFULL, b = (uint64_t)(uintptr_t)f->ev;
			if (p < b || p >= b + (uint64_t)f->ev_n * 16) f->n_erdp_outside++;
		}
		return;
	}
	if (off >= x->db_off && off < x->db_off + 4 * 256) {
		if (off == x->db_off) { f->n_db0++; run_cmd_ring(f); } else f->n_db_other++;
		return;
	}
}

void xhci_wr64(struct ax_xhci *x, u32 off, u64 v)
{
	xhci_wr32(x, off, (u32)v);
	xhci_wr32(x, off + 4, (u32)(v >> 32));
}

void xhci_delay_us(struct ax_xhci *x, u32 us)
{
	struct rf *f = FX(x);
	f->delay_calls++; f->now_us += us;
}

void xhci_ring_doorbell(struct ax_xhci *x, u8 slot, u8 target)
{
	xhci_wr32(x, x->db_off + 4u * slot, target);
}
