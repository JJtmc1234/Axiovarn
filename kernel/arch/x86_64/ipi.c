/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * IPI layer (T034, L04-W05). See ax/ipi.h. The vector table lives here only.
 *
 * Each kind owns one reserved vector with ONE permanent frame trampoline registered at
 * ax_ipi_init(); ax_ipi_register() only fills a slot. That keeps an unregistered kind safe
 * (counted and dropped) and lets handlers be swapped without touching irq.c's tables.
 * ax_irq_dispatch() runs the trampoline after EOI with IF=0.
 *
 * SMP note: the handler slots and counters are written with IF=0 on the local CPU only
 * for registration (boot time) and counters are per-kind, updated by whichever CPU takes
 * the IPI; a lost increment under contention is possible and acceptable for statistics.
 * Handler pointers are written once at boot before APs run (AX_ARCH_ENABLE_SMP).
 */
#include <stddef.h>
#include <ax/ipi.h>
#include <ax/irq.h>
#include <ax/irq_ext.h>
#include "lapic.h"
#include "lapic_icr.h"

#define IPI_VEC_BASE 0xF0u

_Static_assert(IPI_VEC_BASE + AX_IPI_NKINDS - 1 < LAPIC_SPURIOUS_VECTOR,
	       "IPI vectors must stay below the LAPIC spurious vector");
_Static_assert(IPI_VEC_BASE >= 0x40, "IPI vectors collide with the allocator's low range");

static ax_ipi_fn handler[AX_IPI_NKINDS];
static volatile uint64_t n_received[AX_IPI_NKINDS];
static volatile uint64_t n_unhandled[AX_IPI_NKINDS];
static uint32_t apic_of_cpu[AX_IPI_MAX_CPUS];
static uint8_t  apic_known[AX_IPI_MAX_CPUS];
static int inited;

int ax_ipi_vector(unsigned kind)
{
	return kind < AX_IPI_NKINDS ? (int)(IPI_VEC_BASE + kind) : -1;
}

static struct ax_regs *ipi_trampoline(struct ax_regs *regs, void *arg)
{
	unsigned kind = (unsigned)(uintptr_t)arg;
	n_received[kind]++;
	ax_ipi_fn fn = handler[kind];
	if (!fn) {
		n_unhandled[kind]++;
		return regs;
	}
	return fn(regs);
}

int ax_ipi_init(void)
{
	if (inited)
		return 0;
	for (unsigned k = 0; k < AX_IPI_NKINDS; k++) {
		uint8_t v = (uint8_t)ax_ipi_vector(k);
		if (ax_irq_reserve(v) != 0)
			return -1;
		if (ax_irq_register_frame(v, ipi_trampoline, (void *)(uintptr_t)k) != 0)
			return -1;
	}
	inited = 1;
	return 0;
}

int ax_ipi_set_apic_id(unsigned cpu, uint32_t apic_id)
{
	if (cpu >= AX_IPI_MAX_CPUS)
		return -1;
	apic_of_cpu[cpu] = apic_id;
	apic_known[cpu] = 1;
	return 0;
}

int ax_ipi_register(unsigned kind, ax_ipi_fn fn)
{
	if (!inited || kind >= AX_IPI_NKINDS || !fn || handler[kind])
		return -1;
	handler[kind] = fn;
	return 0;
}

int ax_ipi_unregister(unsigned kind)
{
	if (kind >= AX_IPI_NKINDS || !handler[kind])
		return -1;
	handler[kind] = NULL;
	return 0;
}

int ax_ipi_send(unsigned cpu, unsigned kind)
{
	if (!inited || kind >= AX_IPI_NKINDS || cpu >= AX_IPI_MAX_CPUS || !apic_known[cpu])
		return -1;
	return ax_lapic_ipi(apic_of_cpu[cpu], (uint8_t)ax_ipi_vector(kind), AX_ICR_MODE_FIXED,
			    AX_ICR_LEVEL_ASSERT) ? -2 : 0;
}

int ax_ipi_send_others(unsigned kind)
{
	if (!inited || kind >= AX_IPI_NKINDS)
		return -1;
	return ax_lapic_ipi(0, (uint8_t)ax_ipi_vector(kind), AX_ICR_MODE_FIXED,
			    AX_ICR_LEVEL_ASSERT | AX_ICR_SH_OTHERS) ? -2 : 0;
}

uint64_t ax_ipi_received(unsigned kind)  { return kind < AX_IPI_NKINDS ? n_received[kind] : 0; }
uint64_t ax_ipi_unhandled(unsigned kind) { return kind < AX_IPI_NKINDS ? n_unhandled[kind] : 0; }

#ifdef AX_HOST_TEST
/* Forget init and handlers so a host test can re-run ax_ipi_init() after ax_irq_init(). */
void ax_ipi_host_reset(void)
{
	inited = 0;
	for (unsigned k = 0; k < AX_IPI_NKINDS; k++) {
		handler[k] = NULL;
		n_received[k] = n_unhandled[k] = 0;
	}
	for (unsigned c = 0; c < AX_IPI_MAX_CPUS; c++)
		apic_known[c] = 0;
}
#endif
