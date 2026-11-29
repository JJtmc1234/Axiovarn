/* SPDX-License-Identifier: MIT */
/* W13 review of xhci_cmd_abort. MOCK: xhci_ring.c driven against W08's shared fake xHCI controller (fakexhci.c). Not hardware. Owner: L01-W06.
 * AXSRC: kernel/drivers/usb/xhci_ring.c tests/host/xhci/ring_mem.c */
#include <string.h>
#include <ax/dma.h>
#include "fakexhci.h"
#include "fbtest.h"
#include "ring_mem.h"
#include "../../../kernel/drivers/usb/xhci_core.h"
#include "../../../kernel/drivers/usb/xhci_ring.h"

static struct fakexhci *g_fx; static unsigned g_db0, g_trigger;
static struct ax_xhci_hw g_orig;
/* register-interface wrapper: the Nth write to doorbell 0 makes the model fail with a host system error right after it */
static void hw_write_trig(void *ctx, uint32_t off, uint8_t width, uint64_t val)
{
	g_orig.write(g_orig.ctx, off, width, val);
	if (off == 0x1000 && ++g_db0 == g_trigger && g_trigger) fx_fault(g_fx, FX_F_HSE, 0, 0);
}

struct E { struct fakexhci *fx; struct ax_xhci_hw hw; struct ax_xhci x; struct xhci_rings *r; u64 *dcbaa; };

#define RD(e, o) ((uint32_t)(e)->hw.read((e)->hw.ctx, (o), 4))
#define WR(e, o, v) (e)->hw.write((e)->hw.ctx, (o), 4, (v))

static int env_up(struct E *e, const struct fx_cfg *cfg, u32 cmd_n, u32 ev_n)
{
	rfmem_reset();
	memset(e, 0, sizeof *e);
	e->fx = fx_new(cfg);
	fx_set_phys_map(e->fx, fx_phys_identity, NULL);
	e->hw = fx_hw(e->fx);
	struct ax_xhci *x = &e->x;
	x->hw = &e->hw;
	x->op_off = e->hw.read(e->hw.ctx, 0, 1);
	x->db_off = RD(e, 0x14); x->rt_off = RD(e, 0x18);
	x->max_slots = RD(e, 4) & 0xFF; x->max_slots_en = x->max_slots; x->max_ports = (RD(e, 4) >> 24) & 0xFF;
	x->ac64 = RD(e, 0x10) & 1; x->mmio_len = 0x10000;
	WR(e, x->op_off + FX_USBCMD, FX_CMD_HCRST);                 /* reset like W05's core does, then the rest */
	for (int i = 0; i < 1000 && (RD(e, x->op_off + FX_USBCMD) & FX_CMD_HCRST); i++) e->hw.delay_us(e->hw.ctx, 10);
	for (int i = 0; i < 1000 && (RD(e, x->op_off + FX_USBSTS) & FX_STS_CNR); i++) e->hw.delay_us(e->hw.ctx, 10);
	uint64_t ph = 0;
	e->dcbaa = (u64 *)ax_dma_alloc_flags(2048, 64, 0, &ph);
	WR(e, x->op_off + FX_CONFIG, x->max_slots_en);
	xhci_wr64(x, x->op_off + FX_DCBAAP, ph);
	int rc = xhci_rings_init(x, cmd_n, ev_n);
	e->r = XHCI_RINGS(x);
	if (rc) return rc;
	WR(e, x->op_off + FX_USBCMD, FX_CMD_RS);
	for (int i = 0; i < 1000 && (RD(e, x->op_off + FX_USBSTS) & FX_STS_HCH); i++) e->hw.delay_us(e->hw.ctx, 10);
	return 0;
}
static void env_down(struct E *e)
{
	WR(e, e->x.op_off + FX_USBCMD, 0);
	xhci_rings_free(&e->x);
	ax_dma_free(e->dcbaa, 2048);
	fx_free(e->fx);
	CHECK_EQ(rfmem.live, 0);
}
static int noop(struct E *e, struct xhci_trb *c)
{
	struct xhci_trb in = {0, 0, 0, XHCI_TRB_MK(XHCI_CMD_NOOP, 0)};
	return xhci_cmd(&e->x, &in, c);
}
static void clean(struct E *e, const char *what)
{
	const struct fx_stats *s = fx_get_stats(e->fx);
	if (s->violations || s->bad_width || s->bad_offset) {
		printf("  fake reports for %s: violations %llu bad_width %llu bad_offset %llu\n", what,
		       (unsigned long long)s->violations, (unsigned long long)s->bad_width, (unsigned long long)s->bad_offset);
		for (unsigned i = 0; i < 4 && fx_violation(e->fx, i); i++) printf("    %s\n", fx_violation(e->fx, i));
	}
	CHECK_EQ(s->violations, 0);
	CHECK_EQ(s->bad_width, 0);
	CHECK_EQ(s->bad_offset, 0);
}

static struct E *g_e; static int g_race;
static void hw_write_race(void *ctx, uint32_t off, uint8_t width, uint64_t val)
{
	if (g_race && off == g_e->x.op_off + FX_CRCR && (val & FX_CRCR_CA)) {   /* the command completes just before CA lands */
		uint64_t p = g_e->r->cmd_pending_phys; uint32_t ev[4];
		g_race = 0;
		ev[0] = (uint32_t)p; ev[1] = (uint32_t)(p >> 32); ev[2] = (1u << 24) | 0; ev[3] = (33u << 10) | (5u << 24);   /* cc 1, Cmd Completion, slot 5 */
		fx_inject_event_valid(g_fx, ev);
		ev[0] = (uint32_t)p; ev[2] = 24u << 24; ev[3] = 33u << 10;                                                  /* cc 24 behind it */
		fx_inject_event_valid(g_fx, ev);
	}
	g_orig.write(g_orig.ctx, off, width, val);
}

int main(void)
{
	FBT_BEGIN("xhci_cmd_abort review (W13)");
	struct fx_cfg cfg; fx_cfg_default(&cfg);
	struct E e; struct xhci_trb c; int rc;
	static const u32 sizes[] = { 17, 18, 19, 21, 33 };

	/* K1 restart at every ring position and several ring sizes (n-1 not a multiple of 4: the Link TRB sits mid-group) */
	for (unsigned s = 0; s < sizeof sizes / sizeof sizes[0]; s++)
		for (int k = 0; k < 2 * (int)sizes[s] + 3; k++) {
			CHECK_EQ(env_up(&e, &cfg, sizes[s], 16), 0);
			for (int i = 0; i < k; i++) CHECK_EQ(noop(&e, &c), 0);
			fx_fault(e.fx, FX_F_CMD_STUCK, 0, 1);
			CHECK_EQ(noop(&e, &c), XHCI_E_TIMEOUT);
			CHECK_EQ(xhci_cmd_abort(&e.x), 0);
			for (int i = 0; i < 3 * (int)sizes[s]; i++) if (noop(&e, &c)) { CHECK(0); break; }
			/* a second stuck command and abort in the later lap */
			fx_fault(e.fx, FX_F_CMD_STUCK, 0, 1);
			CHECK_EQ(noop(&e, &c), XHCI_E_TIMEOUT);
			CHECK_EQ(xhci_cmd_abort(&e.x), 0);
			for (int i = 0; i < (int)sizes[s] + 2; i++) if (noop(&e, &c)) { CHECK(0); break; }
			clean(&e, "K1");
			env_down(&e);
		}

	/* A1 Enable Slot completes in the window between the late-completion look and CA: the slot is allocated in the controller,
	 * the completion (with the slot id) is consumed by xhci_cmd_abort, and the caller only sees "0 = ring usable" */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	g_e = &e; g_fx = e.fx; g_orig = e.hw; e.hw.write = hw_write_race;
	{
		struct xhci_trb en = {0, 0, 0, XHCI_TRB_MK(XHCI_CMD_ENABLE_SLOT, 0)};
		fx_fault(e.fx, FX_F_NO_CMD_EVENT, 0, 1);
		CHECK_EQ(xhci_cmd(&e.x, &en, &c), XHCI_E_TIMEOUT);
		CHECK(fx_slot_enabled(e.fx, 1));                       /* the controller did allocate a slot */
		g_race = 1;
		rc = xhci_cmd_abort(&e.x);
		printf("  A1: abort returned %d; the slot id of the completed Enable Slot is not reported to the caller\n", rc);
		CHECK(rc != 0);                                        /* EXPECT: the caller must learn that the command completed (and its result) */
		for (int i = 0; i < 20; i++) CHECK_EQ(noop(&e, &c), 0);   /* stale cc 24 is harmless to later commands */
	}
	clean(&e, "A1");
	e.hw.write = g_orig.write;
	env_down(&e);

	/* A2 lost completion, command executed, ring idle: nothing to abort. CA finds CRR=0 and no cc 24 follows. */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	fx_fault(e.fx, FX_F_NO_CMD_EVENT, 0, 1);
	CHECK_EQ(noop(&e, &c), XHCI_E_TIMEOUT);
	{ uint64_t t0 = fx_now_us(e.fx); rc = xhci_cmd_abort(&e.x);
	  printf("  A2: abort returned %d after %llu ms of (fake) time, next command %d\n", rc, (unsigned long long)((fx_now_us(e.fx) - t0) / 1000), noop(&e, &c)); }
	CHECK_EQ(rc, 0);                                          /* EXPECT: ring idle (CRR=0 before CA) means usable at once */
	clean(&e, "A2");
	env_down(&e);

	/* A3 the 5 s waits are the bound of the whole call: two stuck-forever phases must not add up past ~10.5 s */
	CHECK_EQ(env_up(&e, &cfg, 16, 16), 0);
	fx_fault(e.fx, FX_F_CMD_STUCK, 0, 1);
	CHECK_EQ(noop(&e, &c), XHCI_E_TIMEOUT);
	{ uint64_t t0 = fx_now_us(e.fx); rc = xhci_cmd_abort(&e.x);
	  printf("  A3: stuck command abort %d in %llu ms\n", rc, (unsigned long long)((fx_now_us(e.fx) - t0) / 1000)); }
	CHECK_EQ(rc, 0);
	clean(&e, "A3");
	env_down(&e);
	return FBT_END();
}
