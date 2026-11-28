/* SPDX-License-Identifier: GPL-3.0-only */
/* Suite arch_x86_64_ipi (T034, L04-W05). BSP only: every IPI is a self-IPI sent through
 * ax_ipi_send(), no AP is involved. Plugs into W13's ax_arch_selftest() (test_x86_64.c).
 * Cases: init_ok, self_ipi_handler_runs, eoi_before_handler, round_trip_x10,
 * self_shorthand_ax_lapic_ipi, second_kind,
 * unregistered_counted_no_call (negative control), send_unknown_cpu_refused,
 * send_bad_kind_refused, ipi_invalid_request_refused. send_others is not exercised: with
 * parked APs a real broadcast could hit a CPU that has no IDT yet. */
#ifdef AXV_SELFTEST
#include "test_axv.h"
#include <ax/irq.h>
#include <ax/ipi.h>
#include "lapic.h"
#include "lapic_icr.h"

#define LAPIC_REG_ISR0 0x100

static int isr_set(uint8_t vec)
{
	return (lapic_read(LAPIC_REG_ISR0 + 0x10u * (vec >> 5)) >> (vec & 31)) & 1;
}

static volatile unsigned hits;
static volatile int isr_in_handler = -1;
static volatile unsigned calls_wrong_kind;

static struct ax_regs *resched_h(struct ax_regs *r)
{
	(void)r;
	isr_in_handler = isr_set((uint8_t)ax_ipi_vector(AX_IPI_RESCHED));
	hits++;
	return NULL;	/* NULL = resume the interrupted frame */
}

static struct ax_regs *tlb_h(struct ax_regs *r)
{
	(void)r;
	hits++;
	return r;	/* same pointer = no switch */
}

static struct ax_regs *wrong_h(struct ax_regs *r)
{
	(void)r;
	calls_wrong_kind++;
	return NULL;
}

/* Wait (IF=1) until hits reaches want, bounded by TSC cycles. Returns hits. */
static unsigned wait_hits(unsigned want)
{
	uint64_t c0 = ax_rdtsc();
	while (hits < want && ax_rdtsc() - c0 < 4000000000ULL)
		;
	return hits;
}

unsigned axv_test_ipi(void)
{
	struct axv_suite s;
	axv_begin(&s, "arch_x86_64_ipi");

	int init_rc = ax_ipi_init();
	axv_check(&s, "init_ok", init_rc == 0);
	if (init_rc) {
		axv_end(&s);
		return s.fail;
	}
	ax_ipi_set_apic_id(0, lapic_id());

	hits = 0;
	int reg = ax_ipi_register(AX_IPI_RESCHED, resched_h);
	if (reg) {
		axv_skip(&s, "self_ipi_handler_runs");	/* someone else owns RESCHED already */
		axv_skip(&s, "eoi_before_handler");
		axv_skip(&s, "round_trip_x10");
		axv_skip(&s, "self_shorthand_ax_lapic_ipi");
	} else {
		ax_sti();
		int rc = ax_ipi_send(0, AX_IPI_RESCHED);
		axv_check(&s, "self_ipi_handler_runs", rc == 0 && wait_hits(1) == 1 &&
			  ax_ipi_received(AX_IPI_RESCHED) == 1);
		/* The dispatcher EOIs before a frame handler runs: the vector is already out of
		 * service when the handler reads ISR. */
		axv_check(&s, "eoi_before_handler", isr_in_handler == 0 &&
			  !isr_set((uint8_t)ax_ipi_vector(AX_IPI_RESCHED)));
		int ok = 1;
		for (unsigned n = 2; n <= 11; n++) {
			if (ax_ipi_send(0, AX_IPI_RESCHED) != 0 || wait_hits(n) != n)
				ok = 0;
		}
		axv_check(&s, "round_trip_x10", ok && hits == 11 &&
			  ax_ipi_received(AX_IPI_RESCHED) == 11 && ax_ipi_unhandled(AX_IPI_RESCHED) == 0);
		/* Raw ax_lapic_ipi with the SELF shorthand (destination ignored by hardware). */
		unsigned h0 = hits;
		int src = ax_lapic_ipi(0, (uint8_t)ax_ipi_vector(AX_IPI_RESCHED), AX_ICR_MODE_FIXED,
				       AX_ICR_LEVEL_ASSERT | AX_ICR_SH_SELF);
		axv_check(&s, "self_shorthand_ax_lapic_ipi", src == 0 && wait_hits(h0 + 1) == h0 + 1);
		ax_ipi_unregister(AX_IPI_RESCHED);
	}

	/* A second kind, handler returning the same frame pointer. */
	hits = 0;
	if (ax_ipi_register(AX_IPI_TLB_SHOOTDOWN, tlb_h)) {
		axv_skip(&s, "second_kind");
	} else {
		ax_sti();
		axv_check(&s, "second_kind", ax_ipi_send(0, AX_IPI_TLB_SHOOTDOWN) == 0 &&
			  wait_hits(1) == 1 && ax_ipi_received(AX_IPI_TLB_SHOOTDOWN) == 1);
		ax_ipi_unregister(AX_IPI_TLB_SHOOTDOWN);
	}

	/* Negative control: a kind with no handler is counted and dropped, nothing else runs. */
	if (ax_ipi_register(AX_IPI_STOP, wrong_h) == 0)
		ax_ipi_unregister(AX_IPI_STOP);	/* it was free: keep it free for the control */
	uint64_t rx0 = ax_ipi_received(AX_IPI_CALL_FUNCTION);
	uint64_t un0 = ax_ipi_unhandled(AX_IPI_CALL_FUNCTION);
	unsigned wrong0 = calls_wrong_kind;
	if (ax_ipi_register(AX_IPI_CALL_FUNCTION, wrong_h) == 0) {
		ax_ipi_unregister(AX_IPI_CALL_FUNCTION);	/* free, so unregistered is true */
		ax_sti();
		int rc = ax_ipi_send(0, AX_IPI_CALL_FUNCTION);
		uint64_t c0 = ax_rdtsc();
		while (ax_ipi_received(AX_IPI_CALL_FUNCTION) == rx0 && ax_rdtsc() - c0 < 4000000000ULL)
			;
		axv_check(&s, "unregistered_counted_no_call", rc == 0 &&
			  ax_ipi_received(AX_IPI_CALL_FUNCTION) == rx0 + 1 &&
			  ax_ipi_unhandled(AX_IPI_CALL_FUNCTION) == un0 + 1 &&
			  calls_wrong_kind == wrong0);
	} else {
		axv_skip(&s, "unregistered_counted_no_call");	/* already owned by a real handler */
	}

	axv_check(&s, "send_unknown_cpu_refused", ax_ipi_send(AX_IPI_MAX_CPUS - 1, AX_IPI_RESCHED) == -1);
	axv_check(&s, "send_bad_kind_refused", ax_ipi_send(0, AX_IPI_NKINDS) == -1);
	axv_check(&s, "ipi_invalid_request_refused",
		  ax_lapic_ipi(0, 0x40, 3 /* reserved mode */, AX_ICR_LEVEL_ASSERT | AX_ICR_SH_SELF) == -1);

	axv_end(&s);
	return s.fail;
}

#endif /* AXV_SELFTEST */
