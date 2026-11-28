/* SPDX-License-Identifier: GPL-3.0-only */
/* ACPI power button, kernel glue: port ops, SCI vector, I/O APIC route (T031 slice A, L01-W03).
 * Design and reasons: docs/T031-PLAN.md, "Slice A power button: decision". */
#include <ax/power_button.h>
#include <ax/irq.h>
#include <ax/irq_ext.h>
#include <ax/delay.h>
#include <ax/log.h>

static uint16_t k_in16(uint16_t port)
{ uint16_t v; __asm__ volatile("inw %1, %0" : "=a"(v) : "Nd"(port)); return v; }
static void k_out16(uint16_t port, uint16_t v)
{ __asm__ volatile("outw %0, %1" : : "a"(v), "Nd"(port)); }
static void k_out8(uint16_t port, uint8_t v)
{ __asm__ volatile("outb %0, %1" : : "a"(v), "Nd"(port)); }
static void k_delay(uint32_t us) { ax_udelay(us); }

static const struct ax_pwrbtn_io kio = { k_in16, k_out16, k_out8, k_delay };
static uint32_t sci_gsi;

static void mask_sci(uint32_t gsi) { ax_ioapic_mask(gsi); }

/* Runs with IF=0; the dispatcher sends the EOI after it returns. */
static void sci_isr(struct ax_regs *regs, void *arg)
{
	(void)regs; (void)arg;
	/* level SCI with no source we own: on a storm the line is masked, never spun on */
	ax_pwrbtn_sci_irq(mask_sci, sci_gsi);
}

int ax_power_button_poll(void)
{
	return ax_pwrbtn_sci() == AX_PB_SCI_HANDLED;
}

int ax_power_button_init(const struct ax_pwrbtn_cfg *cfg)
{
	int rc = ax_pwrbtn_core_init(cfg, &kio);
	if (rc) {
		ax_log(AX_LOG_WARN, "power button: unavailable (%d)", rc);
		return rc;
	}
	int poll = 0;
	int vec = ax_irq_alloc_vector();
	sci_gsi = cfg->sci_int < 16 ? ax_ioapic_isa_to_gsi((uint8_t)cfg->sci_int) : cfg->sci_int;
	if (vec < 0 || ax_irq_register_shared((uint8_t)vec, sci_isr, 0) != 0) {
		poll = 1;
	} else {
		/* GSI >= 16: PCI style, level and active low. Below 16: trigger and polarity from the MADT override. */
		uint32_t fl = AX_IOAPIC_MASKED | (cfg->sci_int < 16 ? AX_IOAPIC_FROM_MADT
						   : (AX_IOAPIC_LEVEL | AX_IOAPIC_ACTIVE_LOW));
		if (ax_ioapic_route(sci_gsi, (uint8_t)vec, fl) != 0) {
			ax_irq_unregister((uint8_t)vec, sci_isr, 0);
			ax_irq_free_vector((uint8_t)vec);
			poll = 1;
		}
	}
	/* Enable the event in the chipset before unmasking: a stale press was cleared by enable(), a new one
	 * raises the level SCI and is delivered the moment the pin is unmasked. */
	ax_pwrbtn_core_enable();
	if (!poll && ax_ioapic_unmask(sci_gsi) != 0)
		poll = 1;
	ax_log(AX_LOG_INFO, "power button: %s mode, sci gsi %u", poll ? "POLL" : "SCI", (unsigned)sci_gsi);
	return poll;
}
