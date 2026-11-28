/* SPDX-License-Identifier: MIT */
/* MOCK test: PM1 event block model (STS write-1-to-clear, EN plain RW) behind a port recorder.
 * Nothing here touches hardware; passing proves the core logic only, not QEMU or real firmware. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <ax/boot.h>
#include <ax/power_button.h>
#include "../../../kernel/power/power_button_fadt.h"

/* stubs for the finder's kernel binding (never used here: only ax_fadt_parse is called) */
const struct ax_boot_info *ax_boot_info(void) { static struct ax_boot_info b; return &b; }
size_t ax_boot_memmap_count(void) { return 0; }
const struct ax_memmap_entry *ax_boot_memmap_entry(size_t i) { (void)i; return NULL; }
size_t ax_boot_memmap_dropped(void) { return 0; }
void printk(const char *f, ...) { (void)f; }

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

#define A 0x600u
#define B 0x640u
#define CNT 0x700u
#define SMI 0xb2u

struct op { char kind; uint16_t port; uint16_t val; };   /* 'r' 'w' (16 bit), 'b' (8 bit out) */
static struct op log_[100000];
static int nlog;
static uint16_t stsA, enA, stsB, enB, cnt;
static int smi_enables, sci_en_after_smi;   /* sci_en_after_smi: 1 = SMI sets SCI_EN */
static int delays;
static int elen = 4;
static int no_clear;   /* model fault: PWRBTN_STS ignores the write-1-to-clear (stuck source) */

static void logop(char k, uint16_t p, uint16_t v) { if (nlog < 100000) log_[nlog++] = (struct op){k, p, v}; }

static uint16_t *reg(uint16_t port, int *w1c)
{
	*w1c = 0;
	if (port == A) { *w1c = 1; return &stsA; }
	if (port == A + elen / 2) return &enA;
	if (port == B) { *w1c = 1; return &stsB; }
	if (port == B + elen / 2) return &enB;
	if (port == CNT) return &cnt;
	return 0;
}
static uint16_t m_in16(uint16_t port)
{
	int w; uint16_t *r = reg(port, &w);
	logop('r', port, 0);
	return r ? *r : 0xFFFF;
}
static void m_out16(uint16_t port, uint16_t v)
{
	int w; uint16_t *r = reg(port, &w);
	logop('w', port, v);
	if (!r) return;
	if (w) { if (!no_clear) *r = (uint16_t)(*r & ~v); } else *r = v;
}
static void m_out8(uint16_t port, uint8_t v)
{
	logop('b', port, v);
	if (port == SMI && v == 0xA0) { smi_enables++; if (sci_en_after_smi) cnt |= 1; }
}
static void m_delay(uint32_t us) { (void)us; delays++; }
static const struct ax_pwrbtn_io IO = { m_in16, m_out16, m_out8, m_delay };

static struct ax_pwrbtn_cfg cfg_(void)
{
	struct ax_pwrbtn_cfg c = { .pm1a_evt = A, .pm1b_evt = 0, .pm1a_cnt = CNT, .pm1_evt_len = 4,
				   .smi_cmd = SMI, .acpi_enable = 0xA0, .hw_reduced = 0, .sci_int = 9 };
	return c;
}
static void reset_model(void)
{
	nlog = 0; stsA = enA = stsB = enB = 0; cnt = 1; smi_enables = 0; sci_en_after_smi = 1; delays = 0; elen = 4; no_clear = 0;
}
static int count_w_to(uint16_t port, uint16_t val)
{
	int n = 0;
	for (int i = 0; i < nlog; i++) if (log_[i].kind == 'w' && log_[i].port == port && log_[i].val == val) n++;
	return n;
}
static int writes_to_sts_other(void)
{
	int n = 0;
	for (int i = 0; i < nlog; i++)
		if (log_[i].kind == 'w' && (log_[i].port == A || log_[i].port == B) && log_[i].val != AX_PB_PWRBTN_BIT) n++;
	return n;
}
static int ready_core(const struct ax_pwrbtn_cfg *c) { return ax_pwrbtn_core_init(c, &IO) == 0 && ax_pwrbtn_core_enable() == 0; }

static int cb_calls;
static void cb(void) { cb_calls++; }

static void t_init_rejects(void)
{
	struct ax_pwrbtn_cfg c;
	reset_model();
	CHECK(ax_pwrbtn_core_init(0, &IO) == AX_PB_E_ARGS);
	c = cfg_(); CHECK(ax_pwrbtn_core_init(&c, 0) == AX_PB_E_ARGS);
	struct ax_pwrbtn_io bad = IO; bad.in16 = 0;
	c = cfg_(); CHECK(ax_pwrbtn_core_init(&c, &bad) == AX_PB_E_ARGS);
	c = cfg_(); c.hw_reduced = 1; CHECK(ax_pwrbtn_core_init(&c, &IO) == AX_PB_E_UNSUPPORTED);
	c = cfg_(); c.pm1a_evt = 0; CHECK(ax_pwrbtn_core_init(&c, &IO) == AX_PB_E_UNSUPPORTED);
	c = cfg_(); c.pm1_evt_len = 3; CHECK(ax_pwrbtn_core_init(&c, &IO) == AX_PB_E_UNSUPPORTED);
	c = cfg_(); c.pm1_evt_len = 0; CHECK(ax_pwrbtn_core_init(&c, &IO) == AX_PB_E_UNSUPPORTED);
	c = cfg_(); c.pm1a_evt = 0xFFFE; CHECK(ax_pwrbtn_core_init(&c, &IO) == AX_PB_E_ARGS);   /* STS/EN would wrap */
	c = cfg_(); c.pm1a_evt = 0x10000; CHECK(ax_pwrbtn_core_init(&c, &IO) == AX_PB_E_ARGS);
	c = cfg_(); c.pm1b_evt = 0xFFFD; CHECK(ax_pwrbtn_core_init(&c, &IO) == AX_PB_E_ARGS);
	c = cfg_(); c.pm1a_cnt = 0x10000; CHECK(ax_pwrbtn_core_init(&c, &IO) == AX_PB_E_ARGS);
	c = cfg_(); c.smi_cmd = 0x10000; CHECK(ax_pwrbtn_core_init(&c, &IO) == AX_PB_E_ARGS);
	/* after a failed init nothing is enabled and the SCI path is inert */
	CHECK(ax_pwrbtn_core_enable() == AX_PB_E_ARGS);
	stsA = AX_PB_PWRBTN_BIT; nlog = 0;
	CHECK(ax_pwrbtn_sci() == AX_PB_SCI_NONE && nlog == 0);
}

static void t_acpi_mode(void)
{
	struct ax_pwrbtn_cfg c = cfg_();
	reset_model();   /* SCI_EN already set: no SMI */
	CHECK(ax_pwrbtn_core_init(&c, &IO) == 0 && smi_enables == 0 && delays == 0);
	reset_model(); cnt = 0;   /* SCI_EN off, SMI turns it on */
	CHECK(ax_pwrbtn_core_init(&c, &IO) == 0 && smi_enables == 1);
	reset_model(); cnt = 0; sci_en_after_smi = 0;   /* never turns on: bounded, exactly 300 waits */
	CHECK(ax_pwrbtn_core_init(&c, &IO) == AX_PB_E_ACPI_MODE && smi_enables == 1 && delays == 300);
	reset_model(); cnt = 0; c.smi_cmd = 0;
	CHECK(ax_pwrbtn_core_init(&c, &IO) == AX_PB_E_ACPI_MODE && delays == 0);
	c = cfg_(); reset_model(); cnt = 0; c.acpi_enable = 0;
	CHECK(ax_pwrbtn_core_init(&c, &IO) == AX_PB_E_ACPI_MODE && smi_enables == 0);
	c = cfg_(); c.pm1a_cnt = 0; reset_model(); cnt = 0;   /* no CNT block known: do not touch SMI, go on */
	CHECK(ax_pwrbtn_core_init(&c, &IO) == 0 && smi_enables == 0);
}

static void t_enable_disable(void)
{
	struct ax_pwrbtn_cfg c = cfg_();
	reset_model(); stsA = 0x8101; enA = 0x0421;   /* stale press plus other pending and enabled bits */
	CHECK(ax_pwrbtn_core_init(&c, &IO) == 0);
	nlog = 0;
	CHECK(ax_pwrbtn_core_enable() == 0);
	CHECK(stsA == 0x8001);               /* only bit 8 cleared; WAK and TMR untouched */
	CHECK(enA == 0x0521);                /* bit 8 set, bits 10 and 5 and 0 preserved */
	CHECK(writes_to_sts_other() == 0);
	/* order: STS clear before EN write */
	int iclr = -1, ien = -1;
	for (int i = 0; i < nlog; i++) {
		if (log_[i].kind == 'w' && log_[i].port == A) iclr = i;
		if (log_[i].kind == 'w' && log_[i].port == A + 2) ien = i;
	}
	CHECK(iclr >= 0 && ien > iclr);
	ax_pwrbtn_core_disable();
	CHECK(enA == 0x0421);
	/* longer event block: EN at len/2 */
	reset_model(); elen = 8; c.pm1_evt_len = 8;
	CHECK(ready_core(&c) && enA == AX_PB_PWRBTN_BIT);
	/* PM1b present */
	reset_model(); c = cfg_(); c.pm1b_evt = B; stsB = 0x0100; enB = 0x0002;
	CHECK(ready_core(&c) && stsB == 0 && enB == 0x0102 && enA == 0x0100);
	ax_pwrbtn_core_disable();
	CHECK(enA == 0 && enB == 0x0002);
}

static void t_sci(void)
{
	struct ax_pwrbtn_cfg c = cfg_();
	reset_model(); CHECK(ready_core(&c));
	cb_calls = 0; ax_power_button_set_handler(cb);
	CHECK(ax_pwrbtn_sci() == AX_PB_SCI_NONE);   /* nothing pending */
	stsA = AX_PB_PWRBTN_BIT | 0x0001; nlog = 0;   /* press plus TMR */
	CHECK(ax_pwrbtn_sci() == AX_PB_SCI_HANDLED);
	CHECK(cb_calls == 1 && ax_power_button_pending() == 1 && ax_power_button_total() == 1);
	CHECK(stsA == 0x0001);                         /* TMR still pending: we did not clear it */
	CHECK(writes_to_sts_other() == 0 && count_w_to(A, AX_PB_PWRBTN_BIT) == 1);
	CHECK(nlog <= 3);                              /* read, clear, read back for PM1a only */
	/* a second press before the first was taken */
	stsA |= AX_PB_PWRBTN_BIT;
	CHECK(ax_pwrbtn_sci() == AX_PB_SCI_HANDLED && ax_power_button_pending() == 2 && cb_calls == 2);
	CHECK(ax_power_button_take() == 2 && ax_power_button_pending() == 0 && ax_power_button_take() == 0);
	CHECK(ax_power_button_total() == 2);
	/* no handler registered: flag only */
	ax_power_button_set_handler(0);
	stsA |= AX_PB_PWRBTN_BIT;
	CHECK(ax_pwrbtn_sci() == AX_PB_SCI_HANDLED && cb_calls == 2 && ax_power_button_pending() == 1);
	/* PM1b press only, and both at once give ONE count and ONE callback */
	reset_model(); c.pm1b_evt = B; CHECK(ready_core(&c));
	ax_power_button_set_handler(cb); cb_calls = 0;
	stsB = AX_PB_PWRBTN_BIT; nlog = 0;
	CHECK(ax_pwrbtn_sci() == AX_PB_SCI_HANDLED && stsB == 0 && cb_calls == 1 && nlog <= 6);
	stsA = stsB = AX_PB_PWRBTN_BIT; nlog = 0;
	CHECK(ax_pwrbtn_sci() == AX_PB_SCI_HANDLED && stsA == 0 && stsB == 0 && cb_calls == 2 && nlog <= 6);
	CHECK(ax_power_button_pending() == 2);
	ax_power_button_set_handler(0);
}

static void t_storm(void)
{
	struct ax_pwrbtn_cfg c = cfg_();
	reset_model(); CHECK(ready_core(&c));
	stsA = 0x0001; enA |= 0x0001;   /* some other source keeps the level SCI asserted */
	int r = 0, i;
	for (i = 1; i <= (int)AX_PB_STORM_LIMIT && r != AX_PB_SCI_STORM; i++)
		r = ax_pwrbtn_sci();
	CHECK(r == AX_PB_SCI_STORM && i - 1 == (int)AX_PB_STORM_LIMIT && ax_power_button_storm() == 1);
	CHECK(stsA == 0x0001 && writes_to_sts_other() == 0);
	/* a real press resets the streak: 999 empty, press, 999 empty is not a storm */
	reset_model(); CHECK(ready_core(&c));
	for (i = 0; i < (int)AX_PB_STORM_LIMIT - 1; i++) CHECK(ax_pwrbtn_sci() == AX_PB_SCI_NONE);
	stsA = AX_PB_PWRBTN_BIT;
	CHECK(ax_pwrbtn_sci() == AX_PB_SCI_HANDLED);
	for (i = 0; i < (int)AX_PB_STORM_LIMIT - 1; i++) CHECK(ax_pwrbtn_sci() == AX_PB_SCI_NONE);
	CHECK(ax_power_button_storm() == 0);
	/* storm flag is cleared by a fresh init */
	reset_model(); CHECK(ready_core(&c) && ax_power_button_storm() == 0 && ax_power_button_total() == 0);
}

static void t_stuck_sts(void)
{
	/* PWRBTN_STS cannot be cleared: every SCI looks like a press, so the guard must count read-back failures. */
	struct ax_pwrbtn_cfg c = cfg_();
	reset_model(); CHECK(ready_core(&c));
	no_clear = 1; stsA = AX_PB_PWRBTN_BIT; enA |= AX_PB_PWRBTN_BIT;
	int r = 0, n = 0;
	while (n < 5 * (int)AX_PB_STORM_LIMIT && r != AX_PB_SCI_STORM) { r = ax_pwrbtn_sci(); n++; }
	CHECK(r == AX_PB_SCI_STORM);
	CHECK(n == (int)AX_PB_STORM_LIMIT);          /* trips exactly at the limit, not later */
	CHECK(ax_power_button_storm() == 1);
	CHECK((enA & AX_PB_PWRBTN_BIT) == 0);        /* the source was switched off (PWRBTN_EN) */
	CHECK(writes_to_sts_other() == 0);
	/* the (modelled) level line is now deasserted: STS & EN == 0 */
	CHECK((stsA & enA) == 0);
	/* a one-off stuck read-back does not trip: 999 stuck, then the clear works, then 999 more stuck */
	reset_model(); CHECK(ready_core(&c));
	no_clear = 1; stsA = AX_PB_PWRBTN_BIT;
	for (int i = 0; i < (int)AX_PB_STORM_LIMIT - 1; i++) CHECK(ax_pwrbtn_sci() == AX_PB_SCI_HANDLED);
	no_clear = 0;
	CHECK(ax_pwrbtn_sci() == AX_PB_SCI_HANDLED && stsA == 0);   /* clears this time, stuck counter resets */
	no_clear = 1; stsA = AX_PB_PWRBTN_BIT;
	for (int i = 0; i < (int)AX_PB_STORM_LIMIT - 1; i++) CHECK(ax_pwrbtn_sci() == AX_PB_SCI_HANDLED);
	CHECK(ax_power_button_storm() == 0);
	/* stuck on PM1b only */
	reset_model(); c.pm1b_evt = B; CHECK(ready_core(&c));
	no_clear = 1; stsB = AX_PB_PWRBTN_BIT; enB |= AX_PB_PWRBTN_BIT;
	r = 0; n = 0;
	while (n < 5 * (int)AX_PB_STORM_LIMIT && r != AX_PB_SCI_STORM) { r = ax_pwrbtn_sci(); n++; }
	CHECK(r == AX_PB_SCI_STORM && n == (int)AX_PB_STORM_LIMIT && (enB & AX_PB_PWRBTN_BIT) == 0
	      && (enA & AX_PB_PWRBTN_BIT) == 0);
}

static void t_from_fadt(void)
{
	/* Parse a real FADT image with W01's parser, convert, and run the core on it. */
	uint8_t t[276];
	struct ax_fadt_info fi;
	struct ax_pwrbtn_cfg c;
	memset(t, 0, sizeof t);
	memcpy(t, "FACP", 4);
	t[4] = 276 & 0xff; t[5] = 276 >> 8;
	t[8] = 6;
	t[46] = 9;                                   /* SCI_INT */
	t[48] = 0xb2;                                /* SMI_CMD */
	t[52] = 0xA0; t[53] = 0xA1;                  /* ACPI_ENABLE / DISABLE */
	t[56] = 0x00; t[57] = 0x06;                  /* PM1a_EVT 0x600 */
	t[60] = 0x40; t[61] = 0x06;                  /* PM1b_EVT 0x640 */
	t[64] = 0x00; t[65] = 0x07;                  /* PM1a_CNT 0x700 */
	t[88] = 4; t[89] = 2;                        /* PM1_EVT_LEN, PM1_CNT_LEN */
	uint8_t sum = 0;
	for (unsigned i = 0; i < sizeof t; i++) sum = (uint8_t)(sum + t[i]);
	t[9] = (uint8_t)(0 - sum);
	CHECK(ax_fadt_parse(t, sizeof t, &fi) == AX_FADT_OK);
	memset(&c, 0xEE, sizeof c);
	ax_pwrbtn_cfg_from_fadt(&fi, &c);
	CHECK(c.sci_int == 9 && c.smi_cmd == 0xb2 && c.acpi_enable == 0xA0);
	CHECK(c.pm1a_evt == 0x600 && c.pm1b_evt == 0x640 && c.pm1a_cnt == 0x700 && c.pm1_evt_len == 4);
	CHECK(c.hw_reduced == 0);
	/* the converted config drives the core: ports from the table, PM1b included */
	reset_model(); cnt = 0;
	CHECK(ax_pwrbtn_core_init(&c, &IO) == 0 && smi_enables == 1);
	stsB = AX_PB_PWRBTN_BIT;
	CHECK(ax_pwrbtn_core_enable() == 0 && stsB == 0 && (enA & AX_PB_PWRBTN_BIT) && (enB & AX_PB_PWRBTN_BIT));
	/* HW_REDUCED flag (bit 20) becomes hw_reduced and the core refuses */
	t[112 + 2] |= 0x10; t[9] = 0;
	sum = 0; for (unsigned i = 0; i < sizeof t; i++) sum = (uint8_t)(sum + t[i]);
	t[9] = (uint8_t)(0 - sum);
	CHECK(ax_fadt_parse(t, sizeof t, &fi) == AX_FADT_OK && fi.hw_reduced);
	ax_pwrbtn_cfg_from_fadt(&fi, &c);
	CHECK(c.hw_reduced == 1 && ax_pwrbtn_core_init(&c, &IO) == AX_PB_E_UNSUPPORTED);
	/* no PM1 event block in the table: unsupported, not a crash */
	t[56] = t[57] = 0; t[9] = 0; t[112 + 2] = 0;
	sum = 0; for (unsigned i = 0; i < sizeof t; i++) sum = (uint8_t)(sum + t[i]);
	t[9] = (uint8_t)(0 - sum);
	int pr = ax_fadt_parse(t, sizeof t, &fi);
	if (pr == AX_FADT_OK) {
		ax_pwrbtn_cfg_from_fadt(&fi, &c);
		CHECK(c.pm1a_evt == 0 && ax_pwrbtn_core_init(&c, &IO) == AX_PB_E_UNSUPPORTED);
	} else {
		CHECK(pr == AX_FADT_E_FIELD);   /* parser may reject a table with no PM1a block */
	}
}

static int mask_calls; static uint32_t mask_gsi_seen;
static void m_mask(uint32_t g) { mask_calls++; mask_gsi_seen = g; }

static void t_irq_mask(void)
{
	/* The SCI handler body: the GSI is masked exactly once, with the right GSI, only when the storm trips. */
	struct ax_pwrbtn_cfg c = cfg_();
	reset_model(); CHECK(ready_core(&c));
	mask_calls = 0;
	stsA = AX_PB_PWRBTN_BIT;
	CHECK(ax_pwrbtn_sci_irq(m_mask, 9) == AX_PB_SCI_HANDLED && mask_calls == 0);   /* healthy press: no mask */
	CHECK(ax_pwrbtn_sci_irq(m_mask, 9) == AX_PB_SCI_NONE && mask_calls == 0);
	reset_model(); CHECK(ready_core(&c));
	no_clear = 1; stsA = AX_PB_PWRBTN_BIT; enA |= AX_PB_PWRBTN_BIT;
	int r = 0;
	for (int i = 0; i < (int)AX_PB_STORM_LIMIT - 1; i++) { r = ax_pwrbtn_sci_irq(m_mask, 21); CHECK(r == AX_PB_SCI_HANDLED); }
	CHECK(mask_calls == 0);                                    /* not before the limit */
	r = ax_pwrbtn_sci_irq(m_mask, 21);
	CHECK(r == AX_PB_SCI_STORM && mask_calls == 1 && mask_gsi_seen == 21);
	(void)ax_pwrbtn_sci_irq(0, 21);                          /* NULL mask callback must not crash (ASAN/UBSAN) */
}

int main(void)
{
	t_init_rejects();
	t_acpi_mode();
	t_enable_disable();
	t_sci();
	t_storm();
	t_stuck_sts();
	t_from_fadt();
	t_irq_mask();
	printf("MOCK power_button: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
