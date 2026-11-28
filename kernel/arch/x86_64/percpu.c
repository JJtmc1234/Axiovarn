/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/arch/x86_64/percpu.c - static per-CPU blocks and claiming (T034, L04-W02). See ax/percpu.h. */
#include <ax/percpu.h>
#include <ax/cpu.h>

#define MSR_GS_BASE        0xC0000101u
#define MSR_KERNEL_GS_BASE 0xC0000102u

struct ax_percpu ax_percpu_array[AX_MAX_CPUS];
static uint32_t next_slot;

struct ax_percpu *ax_percpu_claim(uint32_t lapic_id, struct ax_tss *tss)
{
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

void ax_percpu_install(struct ax_percpu *p)
{
	ax_wrmsr(MSR_GS_BASE, (uint64_t)(uintptr_t)p);
	ax_wrmsr(MSR_KERNEL_GS_BASE, 0);
	__atomic_store_n(&p->online, AX_CPU_ONLINE, __ATOMIC_RELEASE);
}
