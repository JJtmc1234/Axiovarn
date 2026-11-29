/* SPDX-License-Identifier: GPL-3.0-only */
/* ACPI power button start-up for kmain: FADT load -> config -> ax_power_button_init (T031, L01-W03).
 * Compiled only with -DAX_ARCH_ENABLE_INTERRUPTS=1, like power_button.c needs an I/O APIC; empty object otherwise.
 * Caller order (L06): ax_power_init() first (it enables ACPI mode), then this, then interrupts on. */
#if defined(AX_ARCH_ENABLE_INTERRUPTS) && AX_ARCH_ENABLE_INTERRUPTS
#include <ax/power_button.h>
#include <ax/printk.h>
#include "../acpi/acpi_fadt.h"
#include "power_button_fadt.h"

#define BTN_LOG_LIMIT 3u   /* presses logged; a stuck source must not flood the console from IRQ context */
static unsigned logged;    /* IF=0 and a single SCI vector: no lock needed; stops counting past the limit */

/* IRQ context, IF=0: at most BTN_LOG_LIMIT + 1 console lines in total, nothing else. The core has already
 * counted the press (ax_power_button_pending/take, they keep counting); shutdown is policy for thread context and
 * is never started from here. */
static void on_button(void)
{
	if (logged < BTN_LOG_LIMIT) {
		logged++;
		printk("power: button event\n");
	} else if (logged == BTN_LOG_LIMIT) {
		logged++;
		printk("power: button event (further presses not logged)\n");
	}
}

int ax_power_button_start(void)
{
	struct ax_fadt_info info;
	struct ax_pwrbtn_cfg cfg;
	int rc = ax_fadt_load(&info);

	if (rc != AX_FADT_OK) {
		printk("power: button unavailable, FADT load failed (%d)\n", rc);
		return rc;
	}
	ax_pwrbtn_cfg_from_fadt(&info, &cfg);
	logged = 0;
	/* the handler goes in first: the SCI can fire the moment init unmasks the pin */
	ax_power_button_set_handler(on_button);
	rc = ax_power_button_init(&cfg);
	if (rc < 0) {
		ax_power_button_set_handler(NULL);
		printk("power: button unavailable, init failed (%d)\n", rc);
		return rc;
	}
	if (rc > 0) {
		/* no SCI route: presses are only seen by ax_power_button_poll(), which nobody calls yet */
		printk("power: button in POLL mode, not ready\n");
		return rc;
	}
	printk("power: ready for button\n");
	return 0;
}
#endif
