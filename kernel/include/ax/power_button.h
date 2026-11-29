/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/power_button.h - ACPI power button (T031 slice A, L01-W03). power.h should include this.
 *
 * Event path: PM1 status PWRBTN_STS -> SCI (I/O APIC) -> ax_pwrbtn_sci() -> flag + optional callback.
 * The handler runs in interrupt context with IF=0: it never blocks, never loops unboundedly (6 port reads and
 * 4 port writes at most, only on the storm path; normally 2 reads and 1 write per press, 1 read when idle) and does no logging. Policy (clean shutdown) belongs to the registered callback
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
#define AX_PB_STS_CLEAR   0x4731u /* stale STS bits cleared at enable: TMR BM GBL PWRBTN SLPBTN RTC PCIEXP (not WAK) */
#define AX_PB_EN_OTHER    0x0621u /* EN bits turned off at enable: TMR GBL SLPBTN RTC */
#define AX_PB_STORM_LIMIT 1000u   /* consecutive SCIs whose PWRBTN_STS stayed set after the clear, before the GSI is masked */

/* Only the FADT facts the button needs (copied from struct ax_fadt_info by the glue). */
struct ax_pwrbtn_cfg {
	uint32_t pm1a_evt, pm1b_evt;   /* I/O ports, 0 = absent */
	uint8_t  pm1_evt_len;          /* bytes of the whole event block; STS = first half, EN = second half */
	int      hw_reduced;
	int      ctl_method;           /* FADT.Flags PWR_BUTTON (bit 4) set: the button is an AML device, fixed event unused */
	uint16_t sci_int;              /* SCI GSI (ISA IRQ number below 16, before the MADT override) */
};

/* Port access, injected so the core runs on the host against a recorder. */
struct ax_pwrbtn_io {
	uint16_t (*in16)(uint16_t port);
	void     (*out16)(uint16_t port, uint16_t v);
	int      (*acpi_enable)(void);  /* ax_power_acpi_enable(): 0 = SCI_EN set; NULL = skip */
};

/* Core (power_button_core.c). Single instance. Not SMP safe: init once on the BSP before the SCI is unmasked. */
int  ax_pwrbtn_core_init(const struct ax_pwrbtn_cfg *cfg, const struct ax_pwrbtn_io *io);
/* Clear stale PWRBTN_STS then set PWRBTN_EN (read-modify-write on EN only: EN bits are plain RW). */
int  ax_pwrbtn_core_enable(void);
/* Disable PWRBTN_EN. */
void ax_pwrbtn_core_disable(void);

#define AX_PB_SCI_NONE    0   /* no power button event: another source on the shared SCI; never counted as a storm */
#define AX_PB_SCI_HANDLED 1
#define AX_PB_SCI_STORM   2   /* PWRBTN_STS would not clear on AX_PB_STORM_LIMIT SCIs in a row (our own source is stuck).
                         PWRBTN_EN is already off; the caller must also mask the GSI */
/* Interrupt-safe. Clears PWRBTN_STS (write 1 to that bit only, never read-modify-write: other STS bits are
 * write-1-to-clear), counts the press, calls the callback once per handled SCI. */
int  ax_pwrbtn_sci(void);
/* ax_pwrbtn_sci() plus: on AX_PB_SCI_STORM call mask_gsi(gsi) once. This is the whole SCI handler body. */
int  ax_pwrbtn_sci_irq(void (*mask_gsi)(uint32_t gsi), uint32_t gsi);

/* I/O APIC route flags for the SCI pin: AX_IOAPIC_MASKED plus AX_IOAPIC_FROM_MADT when a MADT override exists for
 * this GSI (has_override(gsi) != 0), else AX_IOAPIC_LEVEL | AX_IOAPIC_ACTIVE_LOW (SCI without an override is
 * level, active low). A NULL predicate means no override. */
uint32_t ax_pwrbtn_route_flags(uint32_t gsi, int (*has_override)(uint32_t gsi));

/* Public API */
void ax_power_button_set_handler(void (*fn)(void));   /* NULL = none; fn runs in IRQ context, must not block */
uint32_t ax_power_button_pending(void);                /* presses since last take, not cleared */
uint32_t ax_power_button_take(void);                   /* returns and clears the press count */
uint32_t ax_power_button_total(void);                  /* presses since init */
int  ax_power_button_storm(void);                      /* 1 if the SCI was masked by the storm guard */

/* Kernel glue (power_button.c). Needs ax_fadt_load() info, the IRQ layer up (arch_init done, kernel built with
 * -DAX_ARCH_ENABLE_INTERRUPTS=1, else there is no I/O APIC) and thread context. ax_power_init() MUST run first:
 * without it ax_power_acpi_enable() fails and this returns AX_PB_E_ACPI_MODE (seen on QEMU q35).
 * Returns 0 in SCI mode, 1 in POLL mode (IRQ route failed: call ax_power_button_poll() periodically),
 * negative AX_PB_E_* on failure. */
int  ax_power_button_init(const struct ax_pwrbtn_cfg *cfg);
/* kmain entry (power_button_start.c, built only with -DAX_ARCH_ENABLE_INTERRUPTS=1): ax_fadt_load, config,
 * handler (logs "power: button event", never shuts down), ax_power_button_init. Call after ax_power_init().
 * Prints exactly one line: "power: ready for button" on SCI mode (returns 0); a "power: button ..." failure line
 * otherwise (returns the FADT or AX_PB_E_* error, or 1 in POLL mode). Never panics. */
int  ax_power_button_start(void);
/* Thread context. Same code as the SCI handler. Returns 1 if a press was seen. */
int  ax_power_button_poll(void);

#endif
