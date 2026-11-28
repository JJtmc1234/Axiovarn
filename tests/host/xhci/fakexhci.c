/* SPDX-License-Identifier: MIT */
/* MOCK: fake xHCI controller. See fakexhci.h. Not hardware. Owner: L01-W08. */
#include "fakexhci.h"

#include "nodump.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern void *fake_phys_phys_to_host(uint64_t phys);   /* tests/host/dma/fake_phys.c */

#define MAXV 32
#define MAXREC 64
#define MAXSEG 64

struct fx_port {
	int has_dev;
	enum fx_speed speed;
	uint8_t desc[18];
	uint8_t desc_len;
	enum fx_reset_mode rmode;
	uint32_t reset_us;
	int reset_pending;
	uint64_t reset_done;
	int stall_after, ctl_count;
	int speed_after;              /* -1: attached speed */
	uint32_t portsc;
};

struct fx_slot {
	int enabled, state;           /* state: 0 enabled/disabled, 1 default, 2 addressed */
	int port;
	uint64_t ep0_deq;
	int ep0_dcs, ep0_valid, ep0_halted;
	/* control transfer in progress */
	int setup_seen, ctl_in, ctl_stall, has_data;
	uint16_t ctl_len;
	uint8_t resp[18];
	uint16_t resp_len;
};

struct fx_script { int count; unsigned type; enum fx_cc cc; };
struct fx_fl { int count; uint64_t arg; };

struct fakexhci {
	struct fx_cfg c;
	uint64_t now;
	uint64_t accesses;
	struct fx_stats st;
	fx_phys_map_fn map; void *map_ctx;
	/* operational */
	uint32_t usbcmd, usbsts, config, dnctrl;
	uint64_t crcr_ptr, dcbaap;
	int crr, cmd_ccs;
	uint64_t cmd_deq;
	int hcrst_pending; uint64_t hcrst_done, cnr_done; int cnr_never;
	/* interrupter 0 */
	uint32_t iman, imod, erstsz; uint64_t erstba, erdp; int ehb;
	int ev_ready, ev_idx, ev_cycle;
	/* legacy handoff */
	uint32_t leg_ctl, leg_sts; uint64_t os_owned_at; int os_owned_seen;
	int lo_seen[4];                  /* strict_order: low dword written since the last high write (CRCR, DCBAAP, ERSTBA, ERDP) */
	struct fx_port port[256];
	struct fx_slot slot[256];
	struct fx_script cmd_script[8]; int ncs;
	struct fx_script xfer_script;
	uint8_t slot_id_script; int slot_force;
	struct fx_fl fl[16];
	int stuck; uint64_t stuck_at;
	int held_valid; uint32_t held[4];
	struct fx_addr_record rec[MAXREC]; unsigned nrec;
	char viol[MAXV][96]; unsigned nviol;
};

static struct fakexhci *g_cur;

void fx_cfg_default(struct fx_cfg *c)
{
	memset(c, 0, sizeof(*c));
	c->max_slots = 8; c->max_intrs = 1; c->max_ports = 4; c->erst_max_log2 = 4;
	c->cap_len = 0x20; c->db_off = 0x1000; c->rts_off = 0x2000;
	c->read_cost_us = 1; c->hcrst_us = 100; c->cnr_us = 100;
	c->bios_release_us = 50; c->max_accesses = 5000000;
	c->port_events = 1; c->pagesize = 1;
}

/* ---- helpers --------------------------------------------------------------------------------- */
static void viol(struct fakexhci *fx, const char *fmt, ...)
{
	va_list ap;
	fx->st.violations++;
	if (fx->nviol >= MAXV)
		return;
	va_start(ap, fmt);
	vsnprintf(fx->viol[fx->nviol++], sizeof(fx->viol[0]), fmt, ap);
	va_end(ap);
}

static void a32(struct fakexhci *fx, uint64_t phys, const char *what)
{
	if (fx->c.enforce_ac64 && !fx->c.ac64 && (phys >> 32))
		viol(fx, "%s 0x%llx is above 4 GiB but HCCPARAMS1.AC64 = 0", what, (unsigned long long)phys);
}

void *fx_phys_identity(void *ctx, uint64_t phys, size_t len) { (void)ctx; (void)len; return (void *)(uintptr_t)phys; }
static void *dflt_map(void *ctx, uint64_t phys, size_t len)
{
	(void)ctx;
	void *a = fake_phys_phys_to_host(phys);
	if (!a || (len > 1 && !fake_phys_phys_to_host(phys + len - 1)))
		return NULL;
	return a;
}
void fx_set_phys_map(struct fakexhci *fx, fx_phys_map_fn fn, void *ctx) { fx->map = fn ? fn : dflt_map; fx->map_ctx = ctx; }

static void *gm(struct fakexhci *fx, uint64_t phys, size_t len)
{
	void *p = phys ? fx->map(fx->map_ctx, phys, len) : NULL;
	if (!p) {
		viol(fx, "DMA access to unmapped phys 0x%llx", (unsigned long long)phys);
		fx->usbsts |= FX_STS_HSE;
	}
	return p;
}
static uint32_t gm_rd32(struct fakexhci *fx, uint64_t phys) { uint32_t v = 0; void *p = gm(fx, phys, 4); if (p) memcpy(&v, p, 4); return v; }
static uint64_t gm_rd64(struct fakexhci *fx, uint64_t phys) { uint64_t v = 0; void *p = gm(fx, phys, 8); if (p) memcpy(&v, p, 8); return v; }

uint64_t fx_now_us(const struct fakexhci *fx) { return fx->now; }

static void fx_timers(struct fakexhci *fx);

void fx_advance(struct fakexhci *fx, uint32_t us)
{
	fx->now += us;
	fx_timers(fx);
}

static unsigned op_base(const struct fakexhci *fx) { return fx->c.cap_len; }

/* ---- event ring ------------------------------------------------------------------------------ */
struct seg { uint64_t base; uint32_t size; };

static int erst_read(struct fakexhci *fx, struct seg *s, uint32_t *total)
{
	uint32_t n = fx->erstsz & 0xFFFF, t = 0;
	if (!fx->erstba || n == 0 || n > MAXSEG)
		return 0;
	if (n > (1u << fx->c.erst_max_log2))
		viol(fx, "ERSTSZ %u exceeds ERST Max %u", n, 1u << fx->c.erst_max_log2);
	for (uint32_t i = 0; i < n; i++) {
		s[i].base = gm_rd64(fx, fx->erstba + 16ull * i);
		s[i].size = gm_rd32(fx, fx->erstba + 16ull * i + 8) & 0xFFFF;
		if (s[i].base & 0x3F) viol(fx, "ERST segment %u base 0x%llx not 64-byte aligned", (unsigned)i, (unsigned long long)s[i].base);
		if (s[i].size < 16 || s[i].size > 4096) viol(fx, "ERST segment %u size %u outside 16..4096", (unsigned)i, s[i].size);
		a32(fx, s[i].base, "ERST segment base");
		t += s[i].size;
	}
	*total = t;
	return (int)n;
}

static void ev_init(struct fakexhci *fx)
{
	fx->ev_idx = 0; fx->ev_cycle = 1; fx->ev_ready = (fx->erstba != 0 && (fx->erstsz & 0xFFFF) != 0);
}

static int ev_write(struct fakexhci *fx, const uint32_t trb[4], int cycle_wrong)
{
	struct seg s[MAXSEG];
	uint32_t total = 0, idx, acc = 0;
	int n, i;
	if (!fx->ev_ready || !(fx->usbcmd & FX_CMD_RS)) {
		fx->st.events_dropped_full++;
		return -1;
	}
	n = erst_read(fx, s, &total);
	if (n == 0 || total == 0)
		return -1;
	/* free space: dequeue index from ERDP */
	uint32_t deq = 0;
	int found = 0;
	for (i = 0; i < n; i++) {
		if (fx->erdp >= s[i].base && fx->erdp < s[i].base + 16ull * s[i].size) {
			deq = acc + (uint32_t)((fx->erdp - s[i].base) / 16);
			found = 1;
			break;
		}
		acc += s[i].size;
	}
	if (!found)
		deq = 0;
	if (((uint32_t)fx->ev_idx + 1) % total == deq) {
		fx->st.events_dropped_full++;
		return -1;
	}
	idx = (uint32_t)fx->ev_idx;
	acc = 0;
	for (i = 0; i < n; i++) {
		if (idx < acc + s[i].size)
			break;
		acc += s[i].size;
	}
	if (i == n)
		return -1;
	uint64_t addr = s[i].base + 16ull * (idx - acc);
	int cyc = cycle_wrong ? !fx->ev_cycle : fx->ev_cycle;
	void *p = gm(fx, addr, 16);
	if (!p)
		return -1;
	uint32_t w[4] = { trb[0], trb[1], trb[2], (trb[3] & ~1u) | (uint32_t)cyc };
	memcpy(p, w, 16);
	fx->ev_idx = (int)((idx + 1) % total);
	if (fx->ev_idx == 0)
		fx->ev_cycle = !fx->ev_cycle;
	fx->st.events_posted++;
	fx->iman |= 1;           /* IP */
	fx->usbsts |= FX_STS_EINT;
	fx->ehb = 1;
	return 0;
}

int fx_inject_event(struct fakexhci *fx, const uint32_t trb[4])
{
	/* cycle taken from trb[3] bit 0 as given: write with the cycle that matches or is the inverse */
	int wrong = ((int)(trb[3] & 1)) != fx->ev_cycle;
	return ev_write(fx, trb, wrong);
}
int fx_inject_event_valid(struct fakexhci *fx, const uint32_t trb[4]) { return ev_write(fx, trb, 0); }

static int take_fault(struct fakexhci *fx, enum fx_fault k, uint64_t *arg)
{
	if (fx->fl[k].count > 0) {
		fx->fl[k].count--;
		if (arg) *arg = fx->fl[k].arg;
		return 1;
	}
	return 0;
}

/* Common emit with fault hooks. is_cmd selects which NO_*_EVENT fault applies. */
static void emit(struct fakexhci *fx, uint32_t trb[4], int is_cmd)
{
	uint64_t arg;
	if (take_fault(fx, is_cmd ? FX_F_NO_CMD_EVENT : FX_F_NO_XFER_EVENT, NULL))
		return;
	if (is_cmd && !fx->held_valid && take_fault(fx, FX_F_CMD_EVENT_AT_CA, NULL)) {
		memcpy(fx->held, trb, 16); fx->held_valid = 1;     /* released by a CRCR CA/CS write */
		return;
	}
	if (take_fault(fx, FX_F_EVENT_SLOT, &arg))
		trb[3] = (trb[3] & 0x00FFFFFFu) | ((uint32_t)(arg & 0xFF) << 24);
	if (take_fault(fx, FX_F_EVENT_PTR, &arg)) {
		trb[0] = (uint32_t)arg; trb[1] = (uint32_t)(arg >> 32);
	}
	int wrong = take_fault(fx, FX_F_BAD_CYCLE, NULL);
	ev_write(fx, trb, wrong);
	if (take_fault(fx, FX_F_DUP_EVENT, NULL))
		ev_write(fx, trb, 0);
}

static void post_cmd_event(struct fakexhci *fx, uint64_t trb_phys, enum fx_cc cc, int slot)
{
	uint32_t t[4] = { (uint32_t)trb_phys, (uint32_t)(trb_phys >> 32), (uint32_t)cc << 24,
			  (FX_TRB_EV_CMD_COMPLETION << 10) | ((uint32_t)slot << 24) };
	emit(fx, t, 1);
}

static void post_xfer_event(struct fakexhci *fx, uint64_t trb_phys, enum fx_cc cc, uint32_t resid, int slot, int dci)
{
	uint32_t t[4] = { (uint32_t)trb_phys, (uint32_t)(trb_phys >> 32), ((uint32_t)cc << 24) | (resid & 0xFFFFFF),
			  (FX_TRB_EV_TRANSFER << 10) | ((uint32_t)dci << 16) | ((uint32_t)slot << 24) };
	if (fx->fl[FX_F_XFER_RESIDUAL].count > 0) {
		fx->fl[FX_F_XFER_RESIDUAL].count--;
		t[2] = (t[2] & 0xFF000000u) | ((uint32_t)fx->fl[FX_F_XFER_RESIDUAL].arg & 0xFFFFFF);
	}
	if (fx->xfer_script.count > 0) {
		fx->xfer_script.count--;
		t[2] = ((uint32_t)fx->xfer_script.cc << 24) | (resid & 0xFFFFFF);
	}
	fx->st.xfers_done++;
	emit(fx, t, 0);
}

static void post_port_event(struct fakexhci *fx, int port)
{
	uint32_t t[4] = { (uint32_t)port << 24, 0, (uint32_t)FX_CC_SUCCESS << 24, FX_TRB_EV_PORT_STATUS << 10 };
	if (fx->c.port_events && fx->ev_ready && (fx->usbcmd & FX_CMD_RS))
		ev_write(fx, t, 0);
}

/* ---- ports ------------------------------------------------------------------------------------ */
static void port_set_bits(struct fakexhci *fx, int n, uint32_t bits)
{
	uint32_t before = fx->port[n].portsc;
	fx->port[n].portsc |= bits;
	if ((bits & (FX_PORTSC_CSC | FX_PORTSC_PRC | FX_PORTSC_PEC | FX_PORTSC_WRC | FX_PORTSC_PLC | FX_PORTSC_CEC)) &&
	    (before & bits & FX_PORTSC_RW1C & ~FX_PORTSC_PED) != (bits & FX_PORTSC_RW1C & ~FX_PORTSC_PED))
		post_port_event(fx, n);
}

int fx_port_attach(struct fakexhci *fx, int n, enum fx_speed sp, const uint8_t desc[18])
{
	if (n < 1 || n > fx->c.max_ports || sp < 1 || sp > 4 || !desc)
		return -1;
	struct fx_port *p = &fx->port[n];
	p->has_dev = 1; p->speed = sp; memcpy(p->desc, desc, 18); p->desc_len = 18;
	p->stall_after = -1; p->ctl_count = 0;
	p->portsc = (p->portsc & ~(FX_PORTSC_PED | (0xFu << FX_PORTSC_SPEED_SHIFT))) | FX_PORTSC_CCS |
		    ((uint32_t)sp << FX_PORTSC_SPEED_SHIFT) | FX_PORTSC_PP;
	port_set_bits(fx, n, FX_PORTSC_CSC);
	return 0;
}

void fx_port_detach(struct fakexhci *fx, int n)
{
	if (n < 1 || n > fx->c.max_ports)
		return;
	struct fx_port *p = &fx->port[n];
	p->has_dev = 0; p->reset_pending = 0;
	p->portsc &= ~(FX_PORTSC_CCS | FX_PORTSC_PED | FX_PORTSC_PR | (0xFu << FX_PORTSC_SPEED_SHIFT));
	port_set_bits(fx, n, FX_PORTSC_CSC);
}

void fx_port_set_reset(struct fakexhci *fx, int n, enum fx_reset_mode m, uint32_t us)
{
	if (n >= 1 && n <= fx->c.max_ports) { fx->port[n].rmode = m; fx->port[n].reset_us = us; }
}
void fx_port_set_speed_after_reset(struct fakexhci *fx, int n, int id)
{
	if (n >= 1 && n <= fx->c.max_ports) fx->port[n].speed_after = (id < 0 || id > 15) ? -1 : id;
}
void fx_port_set_desc_len(struct fakexhci *fx, int n, uint8_t len)
{
	if (n >= 1 && n <= fx->c.max_ports) fx->port[n].desc_len = len > 18 ? 18 : len;
}
void fx_port_set_stall_after(struct fakexhci *fx, int n, int k)
{
	if (n >= 1 && n <= fx->c.max_ports) fx->port[n].stall_after = k;
}

static void fx_timers(struct fakexhci *fx)
{
	if (fx->hcrst_pending && fx->now >= fx->hcrst_done && fx->c.hcrst_us != 0xFFFFFFFFu) {
		fx->hcrst_pending = 0;
		fx->usbcmd &= ~FX_CMD_HCRST;
	}
	if ((fx->usbsts & FX_STS_CNR) && !fx->hcrst_pending && !fx->cnr_never && fx->now >= fx->cnr_done)
		fx->usbsts &= ~FX_STS_CNR;
	for (int n = 1; n <= fx->c.max_ports; n++) {
		struct fx_port *p = &fx->port[n];
		if (p->reset_pending && p->rmode != FX_PR_NEVER && fx->now >= p->reset_done) {
			p->reset_pending = 0;
			p->portsc &= ~FX_PORTSC_PR;
			{
				uint32_t pls = 0, ped = 0;
				switch (p->rmode) {
				case FX_PR_OK: ped = 1; pls = 0; break;
				case FX_PR_FAIL: ped = 0; pls = 4; break;
				case FX_PR_NOPED: ped = 0; pls = 0; break;
				case FX_PR_BADPLS: ped = 1; pls = 5; break;
				default: break;
				}
				uint32_t sp = p->speed_after >= 0 ? (uint32_t)p->speed_after : (uint32_t)p->speed;
				p->portsc = (p->portsc & ~(FX_PORTSC_PED | (0xFu << FX_PORTSC_PLS_SHIFT) | (0xFu << FX_PORTSC_SPEED_SHIFT))) |
					    (ped ? FX_PORTSC_PED : 0) | (pls << FX_PORTSC_PLS_SHIFT) | (sp << FX_PORTSC_SPEED_SHIFT);
			}
			port_set_bits(fx, n, FX_PORTSC_PRC);
		}
	}
	if (fx->c.legacy_handoff && fx->os_owned_seen && fx->c.bios_release_us != 0xFFFFFFFFu &&
	    fx->now >= fx->os_owned_at + fx->c.bios_release_us)
		fx->leg_ctl &= ~(1u << 16);
}

/* ---- slots, commands and transfers ----------------------------------------------------------- */
static uint32_t csz(const struct fakexhci *fx) { return fx->c.ctx64 ? 64 : 32; }

static void rec_addr(struct fakexhci *fx, int slot, int bsr, uint64_t in, const uint8_t *sc, const uint8_t *ep,
		     uint32_t drop, uint32_t add, enum fx_cc cc)
{
	if (fx->nrec >= MAXREC)
		return;
	struct fx_addr_record *r = &fx->rec[fx->nrec++];
	memset(r, 0, sizeof(*r));
	r->slot_id = (uint8_t)slot; r->bsr = bsr; r->input_ctx_phys = in; r->drop_flags = drop; r->add_flags = add;
	r->result = cc;
	if (sc) memcpy(r->slot_ctx, sc, csz(fx));
	if (ep) memcpy(r->ep0_ctx, ep, csz(fx));
	uint32_t d[8];
	memcpy(d, r->slot_ctx, 16);
	r->route_string = d[0] & 0xFFFFF; r->speed = (d[0] >> 20) & 0xF; r->context_entries = (uint8_t)(d[0] >> 27);
	r->root_hub_port = (d[1] >> 16) & 0xFF;
	memcpy(d, r->ep0_ctx, 32);
	r->cerr = (d[1] >> 1) & 3; r->ep_type = (d[1] >> 3) & 7; r->max_packet = (uint16_t)(d[1] >> 16);
	r->dcs = d[2] & 1;
	r->tr_dequeue = (((uint64_t)d[3] << 32) | d[2]) & ~0xFull;
}

static enum fx_cc cmd_address(struct fakexhci *fx, int slot, uint64_t in, int bsr)
{
	uint8_t sc[64], ep[64];
	uint32_t drop, add;
	struct fx_slot *s;
	if (slot < 1 || slot > fx->c.max_slots || !fx->slot[slot].enabled) {
		rec_addr(fx, slot, bsr, in, NULL, NULL, 0, 0, FX_CC_SLOT_NOT_ENABLED);
		return FX_CC_SLOT_NOT_ENABLED;
	}
	s = &fx->slot[slot];
	if (in & 0x3F)
		viol(fx, "Address Device input context 0x%llx not 64-byte aligned", (unsigned long long)in);
	if (!in) { rec_addr(fx, slot, bsr, in, NULL, NULL, 0, 0, FX_CC_PARAMETER); return FX_CC_PARAMETER; }
	a32(fx, in, "Address Device input context");
	void *ip = gm(fx, in, 3 * csz(fx));
	if (!ip) return FX_CC_PARAMETER;
	memcpy(&drop, ip, 4); memcpy(&add, (uint8_t *)ip + 4, 4);
	memcpy(sc, (uint8_t *)ip + csz(fx), csz(fx));
	memcpy(ep, (uint8_t *)ip + 2 * csz(fx), csz(fx));
	uint64_t dcb = fx->dcbaap ? gm_rd64(fx, fx->dcbaap + 8ull * slot) : 0;
	if (dcb) a32(fx, dcb, "DCBAA device context");
	if (!dcb || (dcb & 0x3F)) {
		viol(fx, "Address Device slot %d: DCBAA entry 0x%llx is empty or unaligned", slot, (unsigned long long)dcb);
		rec_addr(fx, slot, bsr, in, sc, ep, drop, add, FX_CC_PARAMETER);
		return FX_CC_PARAMETER;
	}
	if ((add & 3) != 3 || drop) {
		viol(fx, "Address Device input control: add=0x%x drop=0x%x (need A0|A1, no drops)", add, drop);
		rec_addr(fx, slot, bsr, in, sc, ep, drop, add, FX_CC_PARAMETER);
		return FX_CC_PARAMETER;
	}
	struct fx_addr_record tmp;
	rec_addr(fx, slot, bsr, in, sc, ep, drop, add, FX_CC_SUCCESS);
	tmp = fx->rec[fx->nrec - 1];
	fx->nrec--;
	enum fx_cc cc = FX_CC_SUCCESS;
	a32(fx, tmp.tr_dequeue, "EP0 TR dequeue pointer");
	if (tmp.root_hub_port < 1 || tmp.root_hub_port > fx->c.max_ports) {
		cc = FX_CC_PARAMETER;
	} else if (tmp.context_entries < 1) {
		cc = FX_CC_PARAMETER;
	} else if (tmp.ep_type != 4 || tmp.max_packet == 0 || tmp.tr_dequeue == 0) {
		viol(fx, "Address Device EP0 context invalid (type %u mps %u deq 0x%llx)", tmp.ep_type, tmp.max_packet,
		     (unsigned long long)tmp.tr_dequeue);
		cc = FX_CC_PARAMETER;
	} else if (s->state == 2) {
		cc = FX_CC_CONTEXT_STATE;
	} else {
		struct fx_port *p = &fx->port[tmp.root_hub_port];
		if (!p->has_dev || !(p->portsc & FX_PORTSC_PED)) {
			cc = FX_CC_USB_TRANSACTION;     /* nothing answers on a disabled port */
		} else {
			if (tmp.speed != p->speed)
				viol(fx, "Address Device slot speed %u != port %d speed %d", tmp.speed, tmp.root_hub_port, p->speed);
			if (p->speed == FX_SPEED_SUPER && tmp.max_packet != 512)
				viol(fx, "EP0 max packet %u invalid for SuperSpeed (must be 512)", tmp.max_packet);
			if (p->speed == FX_SPEED_HIGH && tmp.max_packet != 64)
				viol(fx, "EP0 max packet %u invalid for High-Speed (must be 64)", tmp.max_packet);
			if (tmp.route_string != 0)
				viol(fx, "route string 0x%x set for a root-port device", tmp.route_string);
		}
	}
	if (cc == FX_CC_SUCCESS) {
		void *out = gm(fx, dcb, 2 * csz(fx));
		if (!out) return FX_CC_PARAMETER;
		uint32_t d3;
		memcpy(sc + 12, &(uint32_t){0}, 0);
		s->state = bsr ? 1 : 2;
		s->port = tmp.root_hub_port;
		s->ep0_deq = tmp.tr_dequeue; s->ep0_dcs = tmp.dcs; s->ep0_valid = 1; s->ep0_halted = 0; s->setup_seen = 0;
		memcpy(out, sc, csz(fx));
		memcpy((uint8_t *)out + csz(fx), ep, csz(fx));
		memcpy(&d3, (uint8_t *)out + 12, 4);
		d3 = (d3 & 0x07FFFF00u) | ((uint32_t)s->state << 27) | (bsr ? 0 : (uint32_t)slot);
		memcpy((uint8_t *)out + 12, &d3, 4);
		uint32_t e0; memcpy(&e0, (uint8_t *)out + csz(fx), 4);
		e0 = (e0 & ~7u) | 1;   /* EP state running */
		memcpy((uint8_t *)out + csz(fx), &e0, 4);
	}
	tmp.result = cc;
	if (fx->nrec < MAXREC) fx->rec[fx->nrec++] = tmp;
	return cc;
}

static void run_command(struct fakexhci *fx, uint64_t at, const uint32_t t[4])
{
	unsigned type = (t[3] >> 10) & 0x3F;
	int slot = (int)(t[3] >> 24);
	uint64_t param = ((uint64_t)t[1] << 32) | t[0];
	enum fx_cc cc = FX_CC_SUCCESS;
	int forced = 0;
	for (int i = 0; i < fx->ncs; i++) {
		struct fx_script *sc = &fx->cmd_script[i];
		if (sc->count > 0 && (sc->type == 0 || sc->type == type)) {
			sc->count--; cc = sc->cc; forced = 1;
			break;
		}
	}
	fx->st.cmds_done++;
	if (type == FX_TRB_CMD_ENABLE_SLOT) {
		int id = 0;
		if (!forced || cc == FX_CC_SUCCESS) {
			if (!(fx->config & 0xFF)) viol(fx, "Enable Slot while CONFIG.MaxSlotsEn = 0");
			if (fx->slot_force) { id = fx->slot_id_script; fx->slot_force = 0; fx->slot_id_script = 0; cc = FX_CC_SUCCESS; post_cmd_event(fx, at, cc, id); if (id >= 1) { memset(&fx->slot[id], 0, sizeof(fx->slot[id])); fx->slot[id].enabled = 1; } return; }
			if (fx->slot_id_script) { id = fx->slot_id_script; fx->slot_id_script = 0; }
			else for (int i = 1; i <= fx->c.max_slots && i <= (int)(fx->config & 0xFF); i++)
				if (!fx->slot[i].enabled) { id = i; break; }
			if (id < 1 || id > 255) cc = FX_CC_NO_SLOTS;
			else { memset(&fx->slot[id], 0, sizeof(fx->slot[id])); fx->slot[id].enabled = 1; cc = FX_CC_SUCCESS; }
		}
		post_cmd_event(fx, at, cc, cc == FX_CC_SUCCESS ? id : 0);
		return;
	}
	if (forced && cc != FX_CC_SUCCESS) {
		if (type == FX_TRB_CMD_ADDRESS_DEVICE)
			rec_addr(fx, slot, (t[3] >> 9) & 1, param & ~0xFull, NULL, NULL, 0, 0, cc);
		post_cmd_event(fx, at, cc, slot);
		return;
	}
	switch (type) {
	case FX_TRB_CMD_NOOP: break;
	case FX_TRB_CMD_DISABLE_SLOT:
		if (slot < 1 || slot > fx->c.max_slots || !fx->slot[slot].enabled) cc = FX_CC_SLOT_NOT_ENABLED;
		else memset(&fx->slot[slot], 0, sizeof(fx->slot[slot]));
		break;
	case FX_TRB_CMD_ADDRESS_DEVICE: cc = cmd_address(fx, slot, param, (t[3] >> 9) & 1); break;
	case FX_TRB_CMD_CONFIGURE_EP:
	case FX_TRB_CMD_EVALUATE_CTX:
		if (slot < 1 || slot > fx->c.max_slots || !fx->slot[slot].enabled) cc = FX_CC_SLOT_NOT_ENABLED;
		else if (fx->slot[slot].state != 2 && !(type == FX_TRB_CMD_CONFIGURE_EP && (t[3] >> 9 & 1))) cc = FX_CC_CONTEXT_STATE;
		else if (param & 0x3F) { viol(fx, "input context 0x%llx not 64-byte aligned", (unsigned long long)param); cc = FX_CC_PARAMETER; }
		else if (!(type == FX_TRB_CMD_CONFIGURE_EP && (t[3] >> 9 & 1)) && !gm(fx, param, 3 * csz(fx))) cc = FX_CC_PARAMETER;
		break;
	default:
		viol(fx, "unsupported command TRB type %u", type);
		cc = FX_CC_TRB;
	}
	post_cmd_event(fx, at, cc, slot);
}

static void ring_commands(struct fakexhci *fx)
{
	if (!(fx->usbcmd & FX_CMD_RS) || (fx->usbsts & FX_STS_HCH)) {
		viol(fx, "DB0 rung while the controller is halted");
		return;
	}
	if (!fx->crcr_ptr) { viol(fx, "DB0 rung with no command ring pointer"); return; }
	if (fx->stuck) return;                            /* a stuck command: doorbells do nothing until abort/stop */
	fx->crr = 1;
	for (int guard = 0; guard < 4096; guard++) {
		uint32_t t[4];
		void *p = gm(fx, fx->cmd_deq, 16);
		if (!p) break;
		memcpy(t, p, 16);
		if ((int)(t[3] & 1) != fx->cmd_ccs)
			break;                                   /* empty ring */
		unsigned type = (t[3] >> 10) & 0x3F;
		if (type == FX_TRB_LINK) {
			uint64_t tgt = ((uint64_t)t[1] << 32) | t[0];
			if (!tgt || (tgt & 0xF)) { viol(fx, "command ring Link TRB target 0x%llx invalid", (unsigned long long)tgt); break; }
			if (t[3] & 2) fx->cmd_ccs = !fx->cmd_ccs;
			fx->cmd_deq = tgt;
			continue;
		}
		uint64_t at = fx->cmd_deq;
		if (take_fault(fx, FX_F_CMD_STUCK, NULL)) {
			fx->stuck = 1; fx->stuck_at = at;
			return;                               /* CRR stays 1, cmd_deq stays on this TRB */
		}
		fx->cmd_deq += 16;
		run_command(fx, at, t);
	}
	fx->crr = 0;
}

static void ep0_ring(struct fakexhci *fx, int slot)
{
	struct fx_slot *s = &fx->slot[slot];
	if (!s->ep0_valid || s->ep0_halted || s->state < 1) { viol(fx, "doorbell for slot %d EP0 with no running endpoint", slot); return; }
	struct fx_port *pt = &fx->port[s->port];
	for (int guard = 0; guard < 4096; guard++) {
		uint32_t t[4];
		void *p = gm(fx, s->ep0_deq, 16);
		if (!p) break;
		memcpy(t, p, 16);
		if ((int)(t[3] & 1) != s->ep0_dcs)
			break;
		unsigned type = (t[3] >> 10) & 0x3F;
		uint64_t at = s->ep0_deq;
		if (type == FX_TRB_LINK) {
			uint64_t tgt = ((uint64_t)t[1] << 32) | t[0];
			if (!tgt || (tgt & 0xF)) { viol(fx, "transfer ring Link TRB target invalid"); break; }
			if (t[3] & 2) s->ep0_dcs = !s->ep0_dcs;
			s->ep0_deq = tgt;
			continue;
		}
		s->ep0_deq += 16;
		int ioc = (t[3] >> 5) & 1;
		if (type == FX_TRB_SETUP) {
			uint8_t su[8];
			memcpy(su, t, 8);
			if (!((t[3] >> 6) & 1) || (t[2] & 0x1FFFF) != 8)
				viol(fx, "Setup Stage TRB without IDT or length != 8");
			s->setup_seen = 1; s->has_data = 0; s->ctl_stall = 0; s->resp_len = 0;
			s->ctl_len = (uint16_t)(su[6] | su[7] << 8);
			s->ctl_in = su[0] & 0x80;
			if (pt->stall_after >= 0 && pt->ctl_count >= pt->stall_after) s->ctl_stall = 1;
			else if (su[0] == 0x80 && su[1] == 6 && su[3] == 1) {
				uint16_t n = s->ctl_len < pt->desc_len ? s->ctl_len : pt->desc_len;
				memcpy(s->resp, pt->desc, n); s->resp_len = n;
			} else if (su[0] == 0x00 && su[1] == 9) {
				/* SET_CONFIGURATION: accepted */
			} else s->ctl_stall = 1;
			if (ioc) post_xfer_event(fx, at, FX_CC_SUCCESS, 0, slot, 1);
		} else if (type == FX_TRB_DATA) {
			uint32_t len = t[2] & 0x1FFFF;
			int in = (t[3] >> 16) & 1;
			uint64_t buf = ((uint64_t)t[1] << 32) | t[0];
			a32(fx, buf, "data buffer");
			if (!s->setup_seen || s->has_data || in != (s->ctl_in != 0)) {
				viol(fx, "Data Stage TRB out of order or wrong direction");
				post_xfer_event(fx, at, FX_CC_TRB, len, slot, 1);
				continue;
			}
			s->has_data = 1;
			if (s->ctl_stall) {
				post_xfer_event(fx, at, FX_CC_STALL, len, slot, 1);
				s->ep0_halted = 1;
				return;
			}
			uint32_t act = len < s->resp_len ? len : s->resp_len;
			if (in && act) {
				void *b = gm(fx, buf, act);
				if (b) memcpy(b, s->resp, act);
			}
			if (ioc || act < len)
				post_xfer_event(fx, at, act < len ? FX_CC_SHORT_PACKET : FX_CC_SUCCESS, len - act, slot, 1);
		} else if (type == FX_TRB_STATUS) {
			if (!s->setup_seen) {
				viol(fx, "Status Stage TRB without a Setup Stage");
				post_xfer_event(fx, at, FX_CC_TRB, 0, slot, 1);
				continue;
			}
			s->setup_seen = 0;
			if (s->ctl_stall) {
				post_xfer_event(fx, at, FX_CC_STALL, 0, slot, 1);
				s->ep0_halted = 1;
				return;
			}
			pt->ctl_count++;
			if (ioc) post_xfer_event(fx, at, FX_CC_SUCCESS, 0, slot, 1);
		} else if (type == FX_TRB_EVDATA || type == FX_TRB_NORMAL) {
			if (ioc) post_xfer_event(fx, at, FX_CC_SUCCESS, 0, slot, 1);
		} else {
			viol(fx, "unsupported transfer TRB type %u on EP0", type);
			post_xfer_event(fx, at, FX_CC_TRB, 0, slot, 1);
		}
	}
}

/* ---- register file --------------------------------------------------------------------------- */
static int is_reg64(const struct fakexhci *fx, uint32_t off)
{
	unsigned ob = op_base(fx), rb = fx->c.rts_off;
	return off == ob + FX_CRCR || off == ob + FX_DCBAAP || off == rb + FX_ERSTBA(0) || off == rb + FX_ERDP(0);
}

static uint32_t hcs1(const struct fakexhci *fx) { return fx->c.max_slots | ((uint32_t)fx->c.max_intrs << 8) | ((uint32_t)fx->c.max_ports << 24); }

static uint32_t legacy_off(const struct fakexhci *fx) { return fx->c.xecp_layout == 1 ? 0x3010 : 0x3000; }
static int has_xecp(const struct fakexhci *fx) { return fx->c.legacy_handoff || fx->c.xecp_layout == 2 || fx->c.xecp_mode == 1; }

static uint32_t rd32(struct fakexhci *fx, uint32_t off)
{
	unsigned ob = op_base(fx), rb = fx->c.rts_off, db = fx->c.db_off;
	if (off < 0x20) {
		switch (off) {
		case 0x00: return fx->c.cap_len | (0x0100u << 16);
		case 0x04: return hcs1(fx);
		case 0x08: return (fx->c.erst_max_log2 << 4) | ((uint32_t)(fx->c.scratchpads >> 5) << 21) | ((uint32_t)(fx->c.scratchpads & 31) << 27);
		case 0x0C: return 0;
		case 0x10: return (fx->c.ac64 ? 1u : 0) | (fx->c.ctx64 ? 4u : 0) | (fx->c.xecp_mode == 2 ? 0xFFFFu << 16 : has_xecp(fx) ? (0x3000u / 4) << 16 : 0);
		case 0x14: return db;
		case 0x18: return rb;
		default: return 0;
		}
	}
	if (off >= ob && off < ob + 0x400) {
		uint32_t o = off - ob;
		switch (o) {
		case FX_USBCMD: return fx->usbcmd;
		case FX_USBSTS: return fx->usbsts;
		case FX_PAGESIZE: return fx->c.pagesize;
		case FX_DNCTRL: return fx->dnctrl;
		case FX_CRCR: return fx->crr ? (uint32_t)FX_CRCR_CRR : 0;
		case FX_CRCR + 4: return 0;
		case FX_DCBAAP: return (uint32_t)fx->dcbaap;
		case FX_DCBAAP + 4: return (uint32_t)(fx->dcbaap >> 32);
		case FX_CONFIG: return fx->config;
		default: fx->st.bad_offset++; return 0;
		}
	}
	if (off >= ob + 0x400 && off < ob + 0x400 + 0x10u * fx->c.max_ports) {
		uint32_t o = off - ob - 0x400;
		int n = (int)(o / 16) + 1;
		return (o % 16) == 0 ? fx->port[n].portsc : 0;
	}
	if (off >= rb && off < rb + 0x20 + 0x20u * fx->c.max_intrs) {
		uint32_t o = off - rb;
		if (o == 0) return (uint32_t)((fx->now / 125) & 0x3FFF);
		if (o >= 0x20 && o < 0x40) {
			switch (o - 0x20) {
			case 0x00: return fx->iman;
			case 0x04: return fx->imod;
			case 0x08: return fx->erstsz;
			case 0x10: return (uint32_t)fx->erstba;
			case 0x14: return (uint32_t)(fx->erstba >> 32);
			case 0x18: return (uint32_t)fx->erdp | (fx->ehb ? 8u : 0);
			case 0x1C: return (uint32_t)(fx->erdp >> 32);
			}
		}
		return 0;
	}
	if (off >= db && off < db + 4u * (fx->c.max_slots + 1u))
		return 0;
	if (fx->c.xecp_mode == 1 && off >= legacy_off(fx) && off < 0x10000)
		return (off & 4) ? 0 : (2u | (2u << 8));      /* id 2, next = +2 dwords, forever */
	if (fx->c.xecp_layout && off >= 0x3000 && off < 0x3010 && fx->c.xecp_mode == 0) {      /* Supported Protocol cap: USB 3.0, ports 1..max */
		switch (off - 0x3000) {
		case 0: return 2u | (fx->c.xecp_layout == 1 ? (4u << 8) : 0) | (0x0300u << 16);
		case 4: return 0x20425355u;                     /* "USB " */
		case 8: return 1u | ((uint32_t)fx->c.max_ports << 8);
		default: return 0;
		}
	}
	if (fx->c.legacy_handoff && fx->c.xecp_layout != 2 && off >= legacy_off(fx) && off < legacy_off(fx) + 8) {
		if (off == legacy_off(fx)) return 1u | fx->leg_ctl;
		return fx->leg_sts;
	}
	fx->st.bad_offset++;
	return 0;
}

static void hcrst(struct fakexhci *fx)
{
	uint32_t keep_ports[256];
	if (!(fx->usbsts & FX_STS_HCH))
		viol(fx, "HCRST written while HCH=0 (controller must be halted first)");
	for (int n = 1; n <= fx->c.max_ports; n++) keep_ports[n] = fx->port[n].portsc;
	fx->usbcmd = FX_CMD_HCRST; fx->config = 0; fx->dnctrl = 0; fx->dcbaap = 0; fx->crcr_ptr = 0; fx->crr = 0;
	fx->iman = 0; fx->imod = 0; fx->erstsz = 0; fx->erstba = 0; fx->erdp = 0; fx->ehb = 0; fx->ev_ready = 0;
	memset(fx->slot, 0, sizeof(fx->slot));
	for (int n = 1; n <= fx->c.max_ports; n++) {
		struct fx_port *p = &fx->port[n];
		p->portsc = (keep_ports[n] & (FX_PORTSC_CCS | (0xFu << FX_PORTSC_SPEED_SHIFT) | FX_PORTSC_PP)) | FX_PORTSC_PP;
		if (!p->has_dev) p->portsc &= ~(0xFu << FX_PORTSC_SPEED_SHIFT);
		p->reset_pending = 0;
	}
	fx->usbsts = FX_STS_HCH | FX_STS_CNR;
	fx->hcrst_pending = 1;
	fx->hcrst_done = fx->now + (fx->c.hcrst_us == 0xFFFFFFFFu ? 0 : fx->c.hcrst_us);
	fx->cnr_never = fx->c.cnr_us == 0xFFFFFFFFu;
	fx->cnr_done = fx->hcrst_done + (fx->cnr_never ? 0 : fx->c.cnr_us);
}

static void check_scratch(struct fakexhci *fx)
{
	uint64_t arr = fx->dcbaap ? gm_rd64(fx, fx->dcbaap) : 0;
	uint32_t n = fx->c.scratchpads;
	uint32_t ps = fx->c.pagesize ? fx->c.pagesize : 1;
	uint64_t page = 4096ull << __builtin_ctz(ps);
	if (!arr) { viol(fx, "R/S set but DCBAA[0] scratchpad array pointer is 0 (needs %u buffers)", n); return; }
	if (arr & 0x3F) viol(fx, "scratchpad array 0x%llx not 64-byte aligned", (unsigned long long)arr);
	a32(fx, arr, "scratchpad array");
	uint64_t *e = gm(fx, arr, 8ull * n);
	if (!e) return;
	for (uint32_t i = 0; i < n; i++) {
		uint64_t pg = e[i];
		if (!pg) { viol(fx, "scratchpad buffer %u pointer is 0 (array holds fewer than HCSPARAMS2 requires: %u)", i, n); continue; }
		if (pg & (page - 1)) viol(fx, "scratchpad buffer %u 0x%llx not aligned to the %llu-byte controller page", i, (unsigned long long)pg, (unsigned long long)page);
		a32(fx, pg, "scratchpad buffer");
		for (uint32_t j = 0; j < i; j++)
			if (e[j] == pg) { viol(fx, "scratchpad buffers %u and %u share page 0x%llx", j, i, (unsigned long long)pg); break; }
		if (!gm(fx, pg, page)) return;
	}
}

static void wr32(struct fakexhci *fx, uint32_t off, uint32_t v)
{
	unsigned ob = op_base(fx), rb = fx->c.rts_off, db = fx->c.db_off;
	if (off < 0x20) { fx->st.bad_offset++; return; }       /* capability registers are read-only */
	if (off >= ob && off < ob + 0x400) {
		uint32_t o = off - ob;
		if ((fx->usbsts & FX_STS_CNR) && o != FX_USBSTS)
			viol(fx, "operational register 0x%x written while CNR=1", o);
		switch (o) {
		case FX_USBCMD:
			if (v & FX_CMD_HCRST) { hcrst(fx); return; }
			if (fx->hcrst_pending) { viol(fx, "USBCMD written during reset"); return; }
			if ((v & FX_CMD_RS) && !(fx->usbcmd & FX_CMD_RS)) {
				if (!fx->dcbaap) viol(fx, "R/S set with DCBAAP = 0");
				if (!(fx->config & 0xFF)) viol(fx, "R/S set with CONFIG.MaxSlotsEn = 0");
				fx->usbsts &= ~FX_STS_HCH;
				if (fx->c.scratchpads) check_scratch(fx);
			}
			if (!(v & FX_CMD_RS) && (fx->usbcmd & FX_CMD_RS) && !fx->c.hch_stuck) fx->usbsts |= FX_STS_HCH;
			fx->usbcmd = v & (FX_CMD_RS | FX_CMD_INTE | 0x8u | 0xE00u);
			return;
		case FX_USBSTS: fx->usbsts &= ~(v & (FX_STS_EINT | FX_STS_HSE | (1u << 4) | (1u << 10))); return;
		case FX_DNCTRL: fx->dnctrl = v & 0xFFFF; return;
		case FX_CRCR:
		case FX_CRCR + 4: {
			if (o == FX_CRCR && (v & 0x30)) viol(fx, "CRCR written with reserved bits 5:4 set (command ring not 64-byte aligned)");
			if (o == FX_CRCR + 4) a32(fx, (uint64_t)v << 32, "CRCR");
			if (fx->c.strict_order) { if (o == FX_CRCR) fx->lo_seen[0] = 1; else { if (!fx->lo_seen[0]) viol(fx, "CRCR high dword written before low dword"); fx->lo_seen[0] = 0; } }
			if (o == FX_CRCR && (v & (uint32_t)(FX_CRCR_CA | FX_CRCR_CS))) {
				if (fx->held_valid) {                        /* the race: the completion lands as CA is written */
					fx->held_valid = 0;
					ev_write(fx, fx->held, 0);
				}
				if (fx->crr) {
					/* UNVERIFIED, from memory of xHCI 4.6.1.2 (no spec text offline): stop the ring; CA also aborts the command being executed (event cc 25 first),
					 * then Command Ring Stopped (cc 24). Both carry the stopped TRB's address. */
					int ca = (v & (uint32_t)FX_CRCR_CA) != 0;
					uint64_t at = fx->stuck_at;
					fx->crr = 0; fx->stuck = 0; fx->st.cmd_aborts++;
					if (ca) post_cmd_event(fx, at, FX_CC_CMD_ABORTED, 0);
					post_cmd_event(fx, at, FX_CC_CMD_RING_STOPPED, 0);
					return;
				}
				fx->st.ca_idle++;
				return;          /* CA/CS with an idle ring: the whole write is ignored, pointer and RCS too (UNVERIFIED) */
			} else if (fx->crr) {
				viol(fx, "CRCR written while CRR=1 (and neither CA nor CS)");
				return;
			}
			if (o == FX_CRCR) {
				fx->cmd_ccs = v & 1;
				fx->crcr_ptr = (fx->crcr_ptr & 0xFFFFFFFF00000000ull) | (v & ~0x3Full);
			} else {
				fx->crcr_ptr = (fx->crcr_ptr & 0xFFFFFFFFull) | ((uint64_t)v << 32);
			}
			fx->cmd_deq = fx->crcr_ptr;
			return;
		}
		case FX_DCBAAP:
			if (v & 0x3F) viol(fx, "DCBAAP written 0x%x: not 64-byte aligned", v);
			if (fx->c.strict_order) fx->lo_seen[1] = 1;
			fx->dcbaap = (fx->dcbaap & 0xFFFFFFFF00000000ull) | (v & ~0x3Full); return;
		case FX_DCBAAP + 4:
			a32(fx, (uint64_t)v << 32, "DCBAAP");
			if (fx->c.strict_order) { if (!fx->lo_seen[1]) viol(fx, "DCBAAP high dword written before low dword"); fx->lo_seen[1] = 0; }
			fx->dcbaap = (fx->dcbaap & 0xFFFFFFFFull) | ((uint64_t)v << 32); return;
		case FX_CONFIG:
			if ((v & 0xFF) > fx->c.max_slots) viol(fx, "CONFIG.MaxSlotsEn %u exceeds MaxSlots %u", v & 0xFF, fx->c.max_slots);
			fx->config = v & 0x3FF; return;
		default: fx->st.bad_offset++; return;
		}
	}
	if (off >= ob + 0x400 && off < ob + 0x400 + 0x10u * fx->c.max_ports) {
		uint32_t o = off - ob - 0x400;
		int n = (int)(o / 16) + 1;
		struct fx_port *p = &fx->port[n];
		if (o % 16) return;
		if (v & FX_PORTSC_PED) {
			fx->st.port_disable_writes++;
			if (p->portsc & FX_PORTSC_PED)
				viol(fx, "PORTSC %d written with PED=1: this disables the port (read-modify-write?)", n);
			p->portsc &= ~FX_PORTSC_PED;
			p->portsc |= FX_PORTSC_PEC;
		}
		p->portsc &= ~(v & (FX_PORTSC_RW1C & ~FX_PORTSC_PED));
		if ((v & FX_PORTSC_PR) && (p->portsc & FX_PORTSC_CCS) && (p->portsc & FX_PORTSC_PP) && !p->reset_pending) {
			p->portsc |= FX_PORTSC_PR; p->reset_pending = 1;
			p->reset_done = fx->now + (p->reset_us ? p->reset_us : 50);
		}
		return;
	}
	if (off >= rb && off < rb + 0x20 + 0x20u * fx->c.max_intrs) {
		uint32_t o = off - rb;
		if (o < 0x20 || o >= 0x40) { fx->st.bad_offset++; return; }    /* only interrupter 0 modelled */
		switch (o - 0x20) {
		case 0x00: fx->iman = (fx->iman & ~(v & 1u)) ; fx->iman = (fx->iman & ~2u) | (v & 2u); return;
		case 0x04: fx->imod = v; return;
		case 0x08: fx->erstsz = v & 0xFFFF; return;
		case 0x10:
			if (v & 0x3F) viol(fx, "ERSTBA written 0x%x: not 64-byte aligned", v);
			if (fx->c.strict_order) fx->lo_seen[2] = 1;
			fx->erstba = (fx->erstba & 0xFFFFFFFF00000000ull) | (v & ~0x3Full); ev_init(fx); return;
		case 0x14:
			a32(fx, (uint64_t)v << 32, "ERSTBA");
			if (fx->c.strict_order) { if (!fx->lo_seen[2]) viol(fx, "ERSTBA high dword written before low dword"); fx->lo_seen[2] = 0; }
			fx->erstba = (fx->erstba & 0xFFFFFFFFull) | ((uint64_t)v << 32); ev_init(fx); return;
		case 0x18:
			if (fx->c.strict_order) fx->lo_seen[3] = 1;
			if (v & 8) fx->ehb = 0;
			fx->erdp = (fx->erdp & 0xFFFFFFFF00000000ull) | (v & ~0xFull);
			return;
		case 0x1C:
			a32(fx, (uint64_t)v << 32, "ERDP");
			if (fx->c.strict_order) { if (!fx->lo_seen[3]) viol(fx, "ERDP high dword written before low dword"); fx->lo_seen[3] = 0; }
			fx->erdp = (fx->erdp & 0xFFFFFFFFull) | ((uint64_t)v << 32); return;
		}
		return;
	}
	if (off >= db && off < db + 4u * (fx->c.max_slots + 1u)) {
		unsigned n = (off - db) / 4;
		if (fx->usbsts & FX_STS_CNR) viol(fx, "doorbell %u rung while CNR=1", n);
		if (n == 0) {
			fx->st.doorbell_cmd++;
			if (v != 0) viol(fx, "DB0 written with non-zero value 0x%x", v);
			ring_commands(fx);
		} else {
			fx->st.doorbell_slot++;
			if (!(fx->usbcmd & FX_CMD_RS)) { viol(fx, "doorbell %u rung while the controller is halted", n); return; }
			if (!fx->slot[n].enabled) { viol(fx, "doorbell for slot %u that is not enabled", n); return; }
			if ((v & 0xFF) == 1) ep0_ring(fx, (int)n);
			else viol(fx, "doorbell %u target %u not modelled (only EP0 target 1)", n, v & 0xFF);
		}
		return;
	}
	if (fx->c.legacy_handoff && fx->c.xecp_layout != 2 && off >= legacy_off(fx) && off < legacy_off(fx) + 8) {
		if (off == legacy_off(fx)) {
			if ((v & (1u << 24)) && !(fx->leg_ctl & (1u << 24))) { fx->os_owned_at = fx->now; fx->os_owned_seen = 1; }
			fx->leg_ctl = (fx->leg_ctl & ~(1u << 24)) | (v & (1u << 24));
		} else fx->leg_sts &= ~v;
		return;
	}
	fx->st.bad_offset++;
}

static void guard(struct fakexhci *fx)
{
	if (++fx->accesses > fx->c.max_accesses) {
		fprintf(stderr, "MOCK RUNAWAY: driver made more than %llu register accesses without finishing\n",
			(unsigned long long)fx->c.max_accesses);
		_exit(3);
	}
}

static uint64_t hw_read(void *ctx, uint32_t off, uint8_t w)
{
	struct fakexhci *fx = ctx;
	uint64_t v;
	guard(fx);
	fx->st.reads++;
	fx->now += fx->c.read_cost_us;
	fx_timers(fx);
	if (w == 8) {
		if (!is_reg64(fx, off)) { fx->st.bad_width++; return ~0ull; }
		return (uint64_t)rd32(fx, off) | ((uint64_t)rd32(fx, off + 4) << 32);
	}
	if (w == 1 || w == 2) {
		if (off >= 4) { fx->st.bad_width++; }
		v = rd32(fx, off & ~3u) >> (8 * (off & 3));
		return w == 1 ? (v & 0xFF) : (v & 0xFFFF);
	}
	if (w != 4 || (off & 3)) { fx->st.bad_width++; return ~0u; }
	return rd32(fx, off);
}

static void hw_write(void *ctx, uint32_t off, uint8_t w, uint64_t v)
{
	struct fakexhci *fx = ctx;
	guard(fx);
	fx->st.writes++;
	fx_timers(fx);
	if (w == 8) {
		if (!is_reg64(fx, off)) { fx->st.bad_width++; return; }
		wr32(fx, off, (uint32_t)v);
		wr32(fx, off + 4, (uint32_t)(v >> 32));
		return;
	}
	if (w != 4 || (off & 3)) { fx->st.bad_width++; return; }
	wr32(fx, off, (uint32_t)v);
}

static void hw_delay(void *ctx, uint32_t us) { fx_advance(ctx, us); }
static uint64_t hw_now(void *ctx) { return fx_now_us(ctx); }

struct ax_xhci_hw fx_hw(struct fakexhci *fx)
{
	struct ax_xhci_hw h = { hw_read, hw_write, hw_delay, hw_now, fx };
	return h;
}

/* ---- lifecycle -------------------------------------------------------------------------------- */
struct fakexhci *fx_new(const struct fx_cfg *cfg)
{
	struct fakexhci *fx = calloc(1, sizeof(*fx));
	if (!fx) return NULL;
	if (cfg) fx->c = *cfg; else fx_cfg_default(&fx->c);
	if (!fx->c.max_slots) fx->c.max_slots = 1;
	if (!fx->c.max_ports) fx->c.max_ports = 1;
	fx->map = dflt_map;
	fx->usbsts = FX_STS_HCH;
	for (int n = 1; n <= fx->c.max_ports; n++) { fx->port[n].portsc = FX_PORTSC_PP; fx->port[n].stall_after = -1; fx->port[n].speed_after = -1; }
	if (fx->c.legacy_handoff) fx->leg_ctl = 1u << 16;
	return fx;
}
void fx_free(struct fakexhci *fx) { if (fx == g_cur) g_cur = NULL; free(fx); }
void fx_set_current(struct fakexhci *fx) { g_cur = fx; }

#ifdef FX_KERNEL_SHIMS
void ax_udelay(uint32_t us) { if (g_cur) fx_advance(g_cur, us); }
uint64_t ax_clock_us(void) { return g_cur ? fx_now_us(g_cur) : 0; }
#endif

/* ---- scripting and observation ---------------------------------------------------------------- */
void fx_script_cmd(struct fakexhci *fx, unsigned t, enum fx_cc cc, int count)
{
	if (fx->ncs < 8) { fx->cmd_script[fx->ncs++] = (struct fx_script){ count, t, cc }; }
}
void fx_script_xfer(struct fakexhci *fx, enum fx_cc cc, int count) { fx->xfer_script = (struct fx_script){ count, 0, cc }; }
void fx_script_slot_id(struct fakexhci *fx, uint8_t slot) { fx->slot_id_script = slot; fx->slot_force = 0; }
void fx_script_slot_id_force(struct fakexhci *fx, uint8_t slot) { fx->slot_id_script = slot; fx->slot_force = 1; }
void fx_fault(struct fakexhci *fx, enum fx_fault k, uint64_t arg, int count)
{
	if ((int)k >= 0 && (int)k < 16) {
		if (k == FX_F_HSE) { fx->usbsts |= FX_STS_HSE | FX_STS_HCH; return; }
		fx->fl[k].count = count; fx->fl[k].arg = arg;
	}
}
const struct fx_stats *fx_get_stats(const struct fakexhci *fx) { return &fx->st; }
const char *fx_violation(const struct fakexhci *fx, unsigned i) { return i < fx->nviol ? fx->viol[i] : NULL; }
int fx_running(const struct fakexhci *fx) { return (fx->usbcmd & FX_CMD_RS) && !(fx->usbsts & FX_STS_HCH); }
uint32_t fx_peek_op(const struct fakexhci *fx, uint32_t off) { return rd32((struct fakexhci *)fx, fx->c.cap_len + off); }
uint32_t fx_peek_cap(const struct fakexhci *fx, uint32_t off) { return rd32((struct fakexhci *)fx, off); }
uint32_t fx_peek_portsc(const struct fakexhci *fx, int n) { return n >= 1 && n <= fx->c.max_ports ? fx->port[n].portsc : 0; }
int fx_slot_enabled(const struct fakexhci *fx, int s) { return s >= 1 && s < 256 && fx->slot[s].enabled; }
int fx_slot_state(const struct fakexhci *fx, int s) { return s >= 1 && s < 256 ? fx->slot[s].state : 0; }
int fx_event_ring_enqueue_index(const struct fakexhci *fx) { return fx->ev_idx; }
int fx_event_ring_cycle(const struct fakexhci *fx) { return fx->ev_cycle; }
unsigned fx_addr_count(const struct fakexhci *fx) { return fx->nrec; }
const struct fx_addr_record *fx_addr_get(const struct fakexhci *fx, unsigned i) { return i < fx->nrec ? &fx->rec[i] : NULL; }
