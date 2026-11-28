/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/percpu.h - per-CPU block and GS contract (T034, L04-W02). x86-64.
 *
 * GS CONTRACT (the invariant; everything else follows from it)
 *   In ring 0, ALWAYS:  GS_BASE        = &ax_percpu_array[this cpu]
 *                       KERNEL_GS_BASE = the user GS value of the thread that will next return to ring 3
 *   In ring 3:          GS_BASE        = that thread's user GS value (0 until arch_prctl/ELF TLS use it)
 *                       KERNEL_GS_BASE = &ax_percpu_array[this cpu]
 *   SWAPGS is executed ONLY at a ring 3 <-> ring 0 transition, never otherwise:
 *     - isr.S entry: swapgs iff the interrupted frame's CS has RPL 3. Exit: swapgs iff the TARGET frame's
 *       CS has RPL 3 (the frame being returned to, which after a context switch is another thread's).
 *       Ring 0 -> ring 0 interrupts (kernel threads, boot code, idle, nested IRQs) never touch GS, so
 *       "unswapped" kernel contexts need nothing special: they simply keep GS_BASE = percpu.
 *       isr.S already implements exactly this (it decides on CS only, never on MSR contents).
 *     - SYSCALL stub (usermode.c syscall_entry): swapgs first thing, swapgs right before SYSRET.
 *   Per-thread user GS: when the scheduler switches to a thread that will return to ring 3, it must
 *   have that thread's user GS value in KERNEL_GS_BASE (and save the outgoing thread's: its user GS
 *   is in KERNEL_GS_BASE while in ring 0). That is L05's schedule(); it already saves fs_base.
 *
 *   STATUS ON MAIN (read from the code, NOT run): usermode.c does NOT yet follow this contract.
 *   ax_usermode_init and ax_enter_user* write GS_BASE=0 and KERNEL_GS_BASE=&percpu while still in ring 0
 *   (the inverse state, "as if swapped") and then return to ring 3 WITHOUT swapgs. That works for the
 *   explicit drop, but (a) ax_percpu()/gs: accesses are invalid in ring 0 after such a write, and (b) an
 *   isr.S exit from a ring 0 context to a ring 3 frame would swapgs from that state and reach ring 3
 *   with GS_BASE=&percpu and KERNEL_GS_BASE=0, so the next SYSCALL/interrupt entry would run with GS 0.
 *   Converting usermode.c to the contract is L05-W12's change (ax_percpu_install() sets the ring 0
 *   state; explicit drops would swapgs after loading the user GS into KERNEL_GS_BASE).
 *
 *   NMI / #DF / #MC: they can arrive between SYSCALL and its swapgs, or between the exit swapgs and
 *   SYSRET, i.e. in ring 0 with the WRONG GS. isr.S cannot tell (CS is 0x08 in both cases). Handlers
 *   for those vectors must not use gs: until they have checked, e.g. by reading GS_BASE against
 *   ax_percpu_array. Not solved here.
 *
 *   WHO WRITES THE MSRs (reconciled with L05-W12's agent/L05-W12-regs1n usermode.c, read from `git show`, not run):
 *   there, ax_usermode_init() is the ONLY writer on the BSP and writes GS_BASE = &percpu, KERNEL_GS_BASE = 0
 *   (exactly the ring 0 state above). ax_percpu_install() writes the SAME values for the block it is given, so
 *   exactly one of them runs per CPU, once: BSP = ax_usermode_init (after the usermode.c conversion it passes
 *   &ax_percpu_array[0], claimed with ax_percpu_claim) or ax_percpu_install(ax_percpu_claim(..)); APs =
 *   ax_percpu_install() with the block their BSP claimed for them. Neither may run later with a different block, and
 *   ax_enter_user* must not rewrite the pair (regs1n's explicit drops do swapgs instead).
 *
 *   AP bring-up: an AP calls ax_percpu_install() (GS_BASE = its block, KERNEL_GS_BASE = 0) before its
 *   first interrupt can be taken and before its first return to ring 3. Also per AP: EFER.SCE, STAR,
 *   LSTAR, SFMASK (usermode.c's MSRs are per CPU) and its own TSS/GDT.
 *   ax_percpu()/ax_cpu_index() are valid in any ring 0 context that satisfies the invariant, and not
 *   inside the entry stubs before their swapgs / after their exit swapgs.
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
#include <ax/spinlock.h>

#ifndef __ASSEMBLY__

struct ax_tss;
struct ax_thread;
struct ax_aspace;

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
	struct ax_spinlock *pending_unlock;
	uint64_t saved_irq_flags;   /* RESERVED / UNUSED: NOT for hand-off flags. A thread's irq flags stay on its own stack; carrying them
	                             * to another context would restore IF on the wrong one. */
	struct ax_thread *switch_prev;
	uint8_t  idle_sleeping;
	uint8_t  sched_reserved[7]; /* bytes 121..127 stay FREE (e.g. a u8 resched_ipi_sent may go at 121) */
	/* line 2 */
	struct ax_thread *rq_head;
	struct ax_thread *rq_tail;
	uint64_t rq_ready_n;
	union {
		uint64_t raw[AX_PERCPU_RQ_LOCK_SIZE / 8];
		struct ax_spinlock lock;
	} rq_lock;
	uint8_t  rq_reserved[24];
	/* line 3 */
	uint32_t tlb_pending;
	uint32_t tlb_ack;
	uint64_t tlb_addr;
	uint64_t tlb_npages;
	uint64_t tlb_root;
	struct ax_aspace *active_aspace;
	uint8_t  reserved1[24];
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
_Static_assert(sizeof(struct ax_spinlock) <= AX_PERCPU_RQ_LOCK_SIZE, "struct ax_spinlock (8 B, 16 B with AX_SPIN_DEBUG) must fit the rq_lock slot");
AX_PERCPU_PIN(tlb_pending, AX_PERCPU_TLB_PENDING);
AX_PERCPU_PIN(tlb_ack, AX_PERCPU_TLB_ACK);
AX_PERCPU_PIN(tlb_addr, AX_PERCPU_TLB_ADDR);
AX_PERCPU_PIN(tlb_npages, AX_PERCPU_TLB_NPAGES);
AX_PERCPU_PIN(tlb_root, AX_PERCPU_TLB_ROOT);
AX_PERCPU_PIN(active_aspace, AX_PERCPU_ACTIVE_ASPACE);
AX_PERCPU_PIN(reserved1, AX_PERCPU_RESERVED1);
AX_PERCPU_PIN(pending_unlock, AX_PERCPU_PENDING_UNLOCK);
AX_PERCPU_PIN(saved_irq_flags, AX_PERCPU_SAVED_IRQ_FLAGS);
AX_PERCPU_PIN(switch_prev, AX_PERCPU_SWITCH_PREV);
AX_PERCPU_PIN(idle_sleeping, AX_PERCPU_IDLE_SLEEPING);
AX_PERCPU_PIN(sched_reserved, AX_PERCPU_IDLE_SLEEPING + 1);
AX_PERCPU_PIN(rq_reserved, AX_PERCPU_RQ_LOCK + AX_PERCPU_RQ_LOCK_SIZE);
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

/* Pure: the block GS_BASE value `gs` names, or NULL when it is not exactly one slot of ax_percpu_array. Host-testable. */
static inline struct ax_percpu *ax_percpu_slot_of_gs(uint64_t gs)
{
	uint64_t base = (uint64_t)(uintptr_t)ax_percpu_array;
	uint64_t off = gs - base;                       /* wraps huge when gs < base */
	if (off >= (uint64_t)AX_PERCPU_SIZE * AX_MAX_CPUS || (off & (AX_PERCPU_SIZE - 1)))
		return NULL;
	return &ax_percpu_array[off / AX_PERCPU_SIZE];
}

/* 1 only if THIS CPU's GS_BASE is one slot of ax_percpu_array, that block's self points at itself and it is ONLINE
 * (ax_percpu_install ran on this CPU). Safe before install: rdmsr plus a range check, never a %gs: access. x86-64 only. */
int ax_percpu_installed(void);

/* On the CPU that owns `p`: GS_BASE = p, KERNEL_GS_BASE = 0 (kernel-mode state), state = ONLINE.
 * Call with interrupts off. */
void ax_percpu_install(struct ax_percpu *p);

#endif /* !__ASSEMBLY__ */
#endif
