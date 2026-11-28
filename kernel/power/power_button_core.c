/* SPDX-License-Identifier: GPL-3.0-only */
/* ACPI power button core: PM1 status/enable handling over injected port ops (T031 slice A, L01-W03).
 * No kernel dependencies besides the header, so tests/host/power_button builds it unchanged. */
#include <ax/power_button.h>

static struct ax_pwrbtn_cfg cfg;
static struct ax_pwrbtn_io io;
static int ready;
static void (*volatile handler)(void);
static volatile uint32_t pending, total, stuck;
static volatile int storm;

/* STS of block x is at base, EN at base + len/2. */
static uint16_t sts_port(uint32_t base) { return (uint16_t)base; }
static uint16_t en_port(uint32_t base) { return (uint16_t)(base + cfg.pm1_evt_len / 2u); }

int ax_pwrbtn_core_init(const struct ax_pwrbtn_cfg *c, const struct ax_pwrbtn_io *p)
{
	ready = 0; pending = total = stuck = 0; storm = 0;
	if (!c || !p || !p->in16 || !p->out16)
		return AX_PB_E_ARGS;
	if (c->hw_reduced || c->ctl_method || !c->pm1a_evt || c->pm1_evt_len < 4)
		return AX_PB_E_UNSUPPORTED;
	/* A 16-bit port must not wrap: STS and EN must stay inside 0..0xFFFF. */
	if (c->pm1a_evt > 0xFFFFu - c->pm1_evt_len || c->pm1b_evt > 0xFFFFu - c->pm1_evt_len)
		return AX_PB_E_ARGS;
	if (c->pm1a_cnt > 0xFFFFu || c->smi_cmd > 0xFFFFu)
		return AX_PB_E_ARGS;
	cfg = *c; io = *p;

	/* SCI_EN: without ACPI mode the chipset routes events to SMM, not to the SCI. Enable it through SMI_CMD
	 * if needed, then wait a bounded 3 s (300 x 10 ms) for SCI_EN. Idempotent: W02's shutdown path may do it too. */
	if (cfg.pm1a_cnt && !(io.in16((uint16_t)cfg.pm1a_cnt) & AX_PB_SCI_EN)) {
		if (!cfg.smi_cmd || !cfg.acpi_enable || !io.out8)
			return AX_PB_E_ACPI_MODE;
		if (!io.delay_us)
			return AX_PB_E_ARGS;   /* the 3 s wait needs a real delay */
		io.out8((uint16_t)cfg.smi_cmd, cfg.acpi_enable);
		int ok = 0;
		for (int i = 0; i < 300 && !ok; i++) {
			if (io.in16((uint16_t)cfg.pm1a_cnt) & AX_PB_SCI_EN)
				ok = 1;
			else
				io.delay_us(10000);
		}
		if (!ok)
			return AX_PB_E_ACPI_MODE;
	}
	ready = 1;
	return AX_PB_OK;
}

static void en_update(uint32_t base, int set)
{
	if (!base)
		return;
	uint16_t v = io.in16(en_port(base));
	v = set ? (uint16_t)((v & ~AX_PB_EN_OTHER) | AX_PB_PWRBTN_BIT) : (uint16_t)(v & ~AX_PB_PWRBTN_BIT);
	io.out16(en_port(base), v);
}

int ax_pwrbtn_core_enable(void)
{
	if (!ready)
		return AX_PB_E_ARGS;
	/* This module is the only PM1 event owner for now: only PWRBTN is enabled. Other fixed events that firmware
	 * left enabled and pending (RTC, GBL, SLPBTN, TMR) would hold the level SCI asserted and starve the button,
	 * so their EN bits go off and their stale STS bits are cleared (write 1 to the listed bits only; WAK_STS
	 * stays, it tells the sleep code why the machine woke). Order: STS clear first, then EN. */
	io.out16(sts_port(cfg.pm1a_evt), AX_PB_STS_CLEAR);
	if (cfg.pm1b_evt)
		io.out16(sts_port(cfg.pm1b_evt), AX_PB_STS_CLEAR);
	en_update(cfg.pm1a_evt, 1);
	en_update(cfg.pm1b_evt, 1);
	return AX_PB_OK;
}

void ax_pwrbtn_core_disable(void)
{
	if (!ready)
		return;
	en_update(cfg.pm1a_evt, 0);
	en_update(cfg.pm1b_evt, 0);
}

int ax_pwrbtn_sci(void)
{
	if (!ready)
		return AX_PB_SCI_NONE;
	int hit = 0;
	uint32_t blk[2] = { cfg.pm1a_evt, cfg.pm1b_evt };
	for (int i = 0; i < 2; i++) {
		if (!blk[i])
			continue;
		if (io.in16(sts_port(blk[i])) & AX_PB_PWRBTN_BIT) {
			io.out16(sts_port(blk[i]), AX_PB_PWRBTN_BIT);   /* W1C of this bit only */
			hit = 1;
		}
	}
	if (!hit)
		return AX_PB_SCI_NONE;   /* another handler's source on the shared SCI: not ours to judge */
	/* Read back: a PWRBTN_STS that ignores the clear (broken chipset, wrong port) keeps the level SCI asserted
	 * although every SCI "handled" a press. Count that too, or the storm guard would never trip. */
	int still = 0;
	for (int i = 0; i < 2; i++)
		if (blk[i] && (io.in16(sts_port(blk[i])) & AX_PB_PWRBTN_BIT))
			still = 1;
	if (!still)
		stuck = 0;
	else if (++stuck >= AX_PB_STORM_LIMIT)
		goto storm_out;
	__atomic_fetch_add(&pending, 1, __ATOMIC_RELAXED);
	total++;
	void (*fn)(void) = handler;
	if (fn)
		fn();
	return AX_PB_SCI_HANDLED;
storm_out:
	storm = 1;
	ax_pwrbtn_core_disable();   /* stop the source too: PWRBTN_EN off (2 reads, 2 writes at most) */
	return AX_PB_SCI_STORM;
}

/* The whole SCI handler body: core step, then the line mask on a storm. Kept here so the host test covers the
 * decision; the glue only supplies the real ax_ioapic_mask. */
int ax_pwrbtn_sci_irq(void (*mask_gsi)(uint32_t gsi), uint32_t gsi)
{
	int r = ax_pwrbtn_sci();
	if (r == AX_PB_SCI_STORM && mask_gsi)
		mask_gsi(gsi);
	return r;
}

void ax_power_button_set_handler(void (*fn)(void)) { handler = fn; }
uint32_t ax_power_button_pending(void) { return pending; }
uint32_t ax_power_button_take(void) { return __atomic_exchange_n(&pending, 0, __ATOMIC_ACQ_REL); }
uint32_t ax_power_button_total(void) { return total; }
int ax_power_button_storm(void) { return storm; }
