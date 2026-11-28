/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/power_button.h - ACPI power button (T031 slice A, L01-W03). power.h should include this.
 *
 * Event path: PM1 status PWRBTN_STS -> SCI (I/O APIC) -> ax_pwrbtn_sci() -> flag + optional callback.
 * The handler runs in interrupt context with IF=0: it never blocks, never loops unboundedly (6 port reads and
 * 4 port writes at most, only on the storm path; normally 2 and 1) and does no logging. Policy (clean shutdown) belongs to the registered callback
 * or to whoever polls ax_power_button_take(). */
#ifndef AX_POWER_BUTTON_H
#define AX_POWER_BUTTON_H

#include <stdint.h>

#define AX_PB_OK            0
#define AX_PB_E_ARGS      (-1)
#define AX_PB_E_UNSUPPORTED (-2)  /* hw-reduced ACPI or no PM1 event block */
#define AX_PB_E_ACPI_MODE (-3)    /* ACPI mode could not be enabled (SCI_EN stayed 0) */

#define AX_PB_PWRBTN_BIT  0x0100u /* PM1 STS/EN bit 8 */
#define AX_PB_SCI_EN      0x0001u /* PM1 CNT bit 0 */
#define AX_PB_STORM_LIMIT 1000u   /* consecutive SCIs that handled nothing before the GSI is masked */

/* Only the FADT facts the button needs (copied from struct ax_fadt_info by the glue). */
struct ax_pwrbtn_cfg {
	uint32_t pm1a_evt, pm1b_evt;   /* I/O ports, 0 = absent */
	uint32_t pm1a_cnt;             /* I/O port, 0 = absent; used only to check SCI_EN */
	uint8_t  pm1_evt_len;          /* bytes of the whole event block; STS = first half, EN = second half */
	uint32_t smi_cmd;              /* 0 = none */
	uint8_t  acpi_enable;
	int      hw_reduced;
	uint16_t sci_int;              /* SCI GSI (ISA IRQ number below 16, before the MADT override) */
};

/* Port access, injected so the core runs on the host against a recorder. */
struct ax_pwrbtn_io {
	uint16_t (*in16)(uint16_t port);
	void     (*out16)(uint16_t port, uint16_t v);
	void     (*out8)(uint16_t port, uint8_t v);
	void     (*delay_us)(uint32_t us);
};

/* Core (power_button_core.c). Single instance. Not SMP safe: init once on the BSP before the SCI is unmasked. */
int  ax_pwrbtn_core_init(const struct ax_pwrbtn_cfg *cfg, const struct ax_pwrbtn_io *io);
/* Clear stale PWRBTN_STS then set PWRBTN_EN (read-modify-write on EN only: EN bits are plain RW). */
int  ax_pwrbtn_core_enable(void);
/* Disable PWRBTN_EN. */
void ax_pwrbtn_core_disable(void);

#define AX_PB_SCI_NONE    0   /* nothing for us: caller counts it */
#define AX_PB_SCI_HANDLED 1
#define AX_PB_SCI_STORM   2   /* AX_PB_STORM_LIMIT empty SCIs, or SCIs whose PWRBTN_STS would not clear, in a row.
                         PWRBTN_EN is already off; the caller must also mask the GSI */
/* Interrupt-safe. Clears PWRBTN_STS (write 1 to that bit only, never read-modify-write: other STS bits are
 * write-1-to-clear), counts the press, calls the callback once per handled SCI. */
int  ax_pwrbtn_sci(void);

/* Public API */
void ax_power_button_set_handler(void (*fn)(void));   /* NULL = none; fn runs in IRQ context, must not block */
uint32_t ax_power_button_pending(void);                /* presses since last take, not cleared */
uint32_t ax_power_button_take(void);                   /* returns and clears the press count */
uint32_t ax_power_button_total(void);                  /* presses since init */
int  ax_power_button_storm(void);                      /* 1 if the SCI was masked by the storm guard */

/* Kernel glue (power_button.c). Needs ax_fadt_load() info, the IRQ layer up (arch_init done) and thread context.
 * Returns 0 in SCI mode, 1 in POLL mode (IRQ route failed: call ax_power_button_poll() periodically),
 * negative AX_PB_E_* on failure. */
int  ax_power_button_init(const struct ax_pwrbtn_cfg *cfg);
/* Thread context. Same code as the SCI handler. Returns 1 if a press was seen. */
int  ax_power_button_poll(void);

/* Converter from W01's FADT info. Compiled only when kernel/acpi/acpi_fadt.h was included first, so this header
 * does not depend on a branch that is not on main yet. NOT compiled or tested here (that header is not in this tree);
 * sci_int is passed separately to ax_power_button_init. */
#ifdef AX_ACPI_FADT_H
static inline void ax_pwrbtn_cfg_from_fadt(const struct ax_fadt_info *f, struct ax_pwrbtn_cfg *c)
{
	c->pm1a_evt = f->pm1a_evt_blk; c->pm1b_evt = f->pm1b_evt_blk; c->pm1a_cnt = f->pm1a_cnt_blk;
	c->pm1_evt_len = f->pm1_evt_len; c->smi_cmd = f->smi_cmd; c->acpi_enable = f->acpi_enable;
	c->hw_reduced = f->hw_reduced; c->sci_int = f->sci_int;
}
#endif

#endif
