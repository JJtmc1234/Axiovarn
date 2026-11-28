// SPDX-License-Identifier: GPL-3.0-only
/* COM1 RX interrupt hookup. COMPILE-CHECKED ONLY: never run in QEMU.
 * Polling (ax_serial_console_rx_service() from a poll loop) stays the default
 * until this is proven. Uses L04's ax_irq_request_isa (agent/L04-W14 973a607).
 * The dispatcher does the EOI, so the handler does not. */
#include "serial_console.h"
#include "serial_hw.h"

#if __has_include(<ax/irq.h>)
#include <ax/irq.h>
#define AXV_HAVE_IRQ 1
#endif

#define COM1_ISA_IRQ 4

#ifdef AXV_HAVE_IRQ
static void com1_rx_isr(void *ctx)
{
	(void)ctx;
	/* Draining the UART until empty also clears the RX interrupt cause. */
	ax_serial_console_rx_service();
}

int ax_serial_console_enable_irq(void)
{
	int r = ax_irq_request_isa(COM1_ISA_IRQ, com1_rx_isr, 0);
	if (r != 0)
		return r;           /* stay in polling mode */
	ax_ser_rx_irq_enable(1);
	return 0;
}
#else
/* irq.h (L04) not merged into this tree yet: polling only. */
int ax_serial_console_enable_irq(void)
{
	return -1;
}
#endif
