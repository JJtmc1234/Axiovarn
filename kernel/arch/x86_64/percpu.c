/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/arch/x86_64/percpu.c - static per-CPU blocks and claiming (T034, L04-W02). See ax/percpu.h. */
#include <ax/percpu.h>
#include <ax/cpu.h>

#define MSR_GS_BASE        0xC0000101u
#define MSR_KERNEL_GS_BASE 0xC0000102u

struct ax_percpu ax_percpu_array[AX_MAX_CPUS];
static uint32_t next_slot;

/* Idempotent per CPU, keyed by lapic_id: a second claim for the same lapic id returns the same block (a missing tss is filled in;
 * a DIFFERENT non-NULL tss panics, it means two owners disagree about this CPU). Claims are serialised by the caller (the BSP during
 * bring-up); the atomic counter only keeps an accidental overlap from handing out one slot twice, it does not make the
 * scan-then-add below atomic. */
struct ax_percpu *ax_percpu_claim(uint32_t lapic_id, struct ax_tss *tss)
{
	uint32_t n = __atomic_load_n(&next_slot, __ATOMIC_ACQUIRE);
	for (uint32_t k = 0; k < n && k < AX_MAX_CPUS; k++) {
		struct ax_percpu *q = &ax_percpu_array[k];
		if (__atomic_load_n(&q->online, __ATOMIC_ACQUIRE) == AX_CPU_OFFLINE || q->lapic_id != lapic_id)
			continue;
		if (tss && q->tss && q->tss != tss)
			ax_panic("percpu: lapic %u claimed again with a different tss", (unsigned)lapic_id);
		if (tss && !q->tss)
			q->tss = tss;
		return q;
	}
	uint32_t i = __atomic_fetch_add(&next_slot, 1, __ATOMIC_RELAXED);
	if (i >= AX_MAX_CPUS) {
		__atomic_fetch_sub(&next_slot, 1, __ATOMIC_RELAXED);
		return NULL;
	}
	struct ax_percpu *p = &ax_percpu_array[i];
	p->cpu_index = i;
	p->lapic_id = lapic_id;
	p->self = p;
	p->tss = tss;
	__atomic_store_n(&p->online, AX_CPU_CLAIMED, __ATOMIC_RELEASE);
	return p;
}

/* Panics if `p` is not exactly one slot (same test as isr_paranoid) or if this CPU already has a block installed: a second install
 * would silently re-point GS under running code. */
void ax_percpu_install(struct ax_percpu *p)
{
	if (ax_percpu_slot_of_gs((uint64_t)(uintptr_t)p) != p || p->self != p)
		ax_panic("percpu: ax_percpu_install of a block that is not a claimed slot");
	if (ax_percpu_installed())
		ax_panic("percpu: ax_percpu_install called twice on this CPU");
	ax_wrmsr(MSR_GS_BASE, (uint64_t)(uintptr_t)p);
	ax_wrmsr(MSR_KERNEL_GS_BASE, 0);
	__atomic_store_n(&p->online, AX_CPU_ONLINE, __ATOMIC_RELEASE);
}

int ax_percpu_installed(void)
{
	struct ax_percpu *p = ax_percpu_slot_of_gs(ax_rdmsr(MSR_GS_BASE));
	if (!p || p->self != p)
		return 0;
	uint32_t st = __atomic_load_n(&p->online, __ATOMIC_ACQUIRE);
	return st == AX_CPU_ONLINE || st == AX_CPU_PARKED;   /* PARKED = an AP idling in its park loop: GS is still installed */
}
