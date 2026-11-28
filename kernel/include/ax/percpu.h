/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/percpu.h - per-CPU block and GS convention (T034, L04-W02). x86-64.
 *
 * GS CONVENTION (who owns what)
 *   Kernel mode (ring 0 outside the entry/exit stubs):  GS_BASE        = &ax_percpu_array[cpu]
 *                                                        KERNEL_GS_BASE = the user's GS value (0 today)
 *   User mode (ring 3):                                  GS_BASE        = the user's GS value (0 today)
 *                                                        KERNEL_GS_BASE = &ax_percpu_array[cpu]
 *   The two are exchanged by SWAPGS and only there:
 *     - isr.S entry/exit: swapgs iff the interrupted/returned-to CS has RPL 3 (test on the frame's CS,
 *       exit looks at the TARGET frame's CS). Ring 0 -> ring 0 interrupts never touch GS.
 *     - SYSCALL stub (usermode.c syscall_entry): swapgs first thing, swapgs right before SYSRET. It
 *       uses gs:0 (kstack_top) and gs:8 (user_rsp scratch) before any C runs.
 *     - Explicit ring-3 drops that do not come from an interrupt (ax_enter_user*, which write both MSRs
 *       and do NOT swapgs) leave GS_BASE = user, KERNEL_GS_BASE = &percpu, which the next entry's
 *       swapgs turns back into the kernel-mode state above.
 *   Consequence: ax_percpu()/ax_cpu_index() are valid in any kernel context EXCEPT between such an
 *   explicit write of GS_BASE and the next ring 3 entry. Never call them from the entry stubs before
 *   their swapgs or after the exit swapgs.
 *   An AP must run ax_percpu_install() (both MSRs) before its first interrupt can be taken and before
 *   its first return to ring 3 (SYSRET/IRETQ with swapgs would otherwise load a garbage GS).
 *
 * HOW CPUs GET THEIR BLOCK: all blocks come from the static array ax_percpu_array[AX_MAX_CPUS]
 * (BSS, no heap needed). The BSP calls ax_percpu_claim() for itself during early boot and once per AP
 * before waking it, and hands the returned pointer to the AP in its start argument (Limine
 * extra_argument / the trampoline data page). The AP calls ax_percpu_install() with it. Claiming is
 * atomic so it is safe even if two CPUs ever claim concurrently. */
#ifndef AX_PERCPU_H
#define AX_PERCPU_H

#include <stdint.h>
#include <stddef.h>
#include <ax/percpu_layout.h>

#ifndef __ASSEMBLY__

struct ax_tss;
struct ax_thread;

enum ax_cpu_state {
	AX_CPU_OFFLINE = 0,   /* slot unused */
	AX_CPU_CLAIMED = 1,   /* slot handed out, CPU not running kernel code on it yet */
	AX_CPU_ONLINE  = 2,   /* ax_percpu_install() done, scheduling allowed */
	AX_CPU_PARKED  = 3,   /* stopped (panic / hotplug later) */
};

/* Placeholder field names from L05-W08's list; L05 confirms or renames. Offsets are pinned below. */
struct ax_percpu {
	/* line 0 */
	uint64_t kstack_top;          /* gs:0  */
	uint64_t user_rsp;            /* gs:8  */
	struct ax_thread *current;    /* gs:16 */
	uint32_t cpu_index;
	uint32_t lapic_id;
	int32_t  preempt_count;
	uint8_t  need_resched;
	uint8_t  pad0[3];
	struct ax_percpu *self;
	struct ax_tss *tss;
	uint32_t online;              /* enum ax_cpu_state; access with __atomic_* */
	uint32_t flags;
	/* line 1 */
	struct ax_thread *idle;
	uint64_t slice_left;
	uint64_t last_switches;
	uint64_t total_switches;
	uint8_t  sched_reserved[32];
	/* line 2 */
	void    *rq_head;
	void    *rq_tail;
	uint64_t rq_ready_n;
	uint32_t rq_lock;
	uint32_t pad1;
	uint8_t  rq_reserved[32];
	/* line 3 */
	uint32_t tlb_pending;
	uint32_t tlb_ack;
	uint64_t tlb_addr;
	uint64_t tlb_npages;
	uint64_t tlb_root;
	uint8_t  reserved1[32];
} __attribute__((aligned(AX_PERCPU_ALIGN)));

#define AX_PERCPU_PIN(f, off) \
	_Static_assert(offsetof(struct ax_percpu, f) == (off), "struct ax_percpu." #f " offset changed")
AX_PERCPU_PIN(kstack_top, AX_PERCPU_KSTACK_TOP);
AX_PERCPU_PIN(user_rsp, AX_PERCPU_USER_RSP);
AX_PERCPU_PIN(current, AX_PERCPU_CURRENT);
AX_PERCPU_PIN(cpu_index, AX_PERCPU_CPU_INDEX);
AX_PERCPU_PIN(lapic_id, AX_PERCPU_LAPIC_ID);
AX_PERCPU_PIN(preempt_count, AX_PERCPU_PREEMPT);
AX_PERCPU_PIN(need_resched, AX_PERCPU_NEED_RESCHED);
AX_PERCPU_PIN(self, AX_PERCPU_SELF);
AX_PERCPU_PIN(tss, AX_PERCPU_TSS);
AX_PERCPU_PIN(online, AX_PERCPU_ONLINE);
AX_PERCPU_PIN(flags, AX_PERCPU_FLAGS);
AX_PERCPU_PIN(idle, AX_PERCPU_IDLE);
AX_PERCPU_PIN(slice_left, AX_PERCPU_SLICE_LEFT);
AX_PERCPU_PIN(last_switches, AX_PERCPU_LAST_SWITCHES);
AX_PERCPU_PIN(total_switches, AX_PERCPU_TOTAL_SWITCHES);
AX_PERCPU_PIN(rq_head, AX_PERCPU_RQ_HEAD);
AX_PERCPU_PIN(rq_tail, AX_PERCPU_RQ_TAIL);
AX_PERCPU_PIN(rq_ready_n, AX_PERCPU_RQ_READY_N);
AX_PERCPU_PIN(rq_lock, AX_PERCPU_RQ_LOCK);
AX_PERCPU_PIN(tlb_pending, AX_PERCPU_TLB_PENDING);
AX_PERCPU_PIN(tlb_ack, AX_PERCPU_TLB_ACK);
AX_PERCPU_PIN(tlb_addr, AX_PERCPU_TLB_ADDR);
AX_PERCPU_PIN(tlb_npages, AX_PERCPU_TLB_NPAGES);
AX_PERCPU_PIN(tlb_root, AX_PERCPU_TLB_ROOT);
AX_PERCPU_PIN(reserved1, AX_PERCPU_RESERVED1);
AX_PERCPU_PIN(sched_reserved, AX_PERCPU_SCHED + 32);
AX_PERCPU_PIN(rq_reserved, AX_PERCPU_RQ + 32);
_Static_assert(AX_PERCPU_SCHED == AX_PERCPU_IDLE && AX_PERCPU_RQ == AX_PERCPU_RQ_HEAD, "line starts");
_Static_assert(AX_PERCPU_SCHED_SIZE == 64 && AX_PERCPU_RQ_SIZE == 64 && AX_PERCPU_RQ - AX_PERCPU_SCHED == AX_PERCPU_SCHED_SIZE, "sched/rq lines");
_Static_assert(sizeof(struct ax_percpu) == AX_PERCPU_SIZE, "struct ax_percpu size changed");
_Static_assert(_Alignof(struct ax_percpu) == AX_PERCPU_ALIGN, "struct ax_percpu alignment changed");
_Static_assert(AX_MAX_CPUS <= 64, "online/shootdown masks are one u64");

extern struct ax_percpu ax_percpu_array[AX_MAX_CPUS];

/* Block of cpu `idx`, NULL if idx >= AX_MAX_CPUS. Pure; usable before GS is set up. */
static inline struct ax_percpu *ax_percpu_of(unsigned idx)
{
	return idx < AX_MAX_CPUS ? &ax_percpu_array[idx] : NULL;
}

#if defined(__x86_64__)
/* Calling CPU's block / index. Valid only under the GS convention above. */
static inline struct ax_percpu *ax_percpu(void)
{
	struct ax_percpu *p;
	__asm__ volatile("movq %%gs:%c1, %0" : "=r"(p) : "i"(AX_PERCPU_SELF));
	return p;
}
static inline uint32_t ax_cpu_index(void)
{
	uint32_t i;
	__asm__ volatile("movl %%gs:%c1, %0" : "=r"(i) : "i"(AX_PERCPU_CPU_INDEX));
	return i;
}
#endif

/* Hand out the next free slot (index 0 is the first call = the BSP). Fills cpu_index, lapic_id, self,
 * tss, state = CLAIMED, everything else 0. NULL when AX_MAX_CPUS are taken (caller leaves that CPU
 * parked and logs it). */
struct ax_percpu *ax_percpu_claim(uint32_t lapic_id, struct ax_tss *tss);

/* On the CPU that owns `p`: GS_BASE = p, KERNEL_GS_BASE = 0 (kernel-mode state), state = ONLINE.
 * Call with interrupts off. */
void ax_percpu_install(struct ax_percpu *p);

#endif /* !__ASSEMBLY__ */
#endif
