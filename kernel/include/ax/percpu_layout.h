/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/percpu_layout.h - byte offsets of struct ax_percpu, pinned at compile time (T034, L04-W02).
 * Same scheme as ax/regs_layout.h: assembly (SYSCALL stub, isr.S, AP trampoline) uses the AX_PERCPU_*
 * constants, never a literal; ax/percpu.h checks every one against the real struct with _Static_assert.
 *
 * FIXED BY EXISTING CODE (do not move): gs:0 = kstack_top and gs:8 = user_rsp are used by
 * syscall_entry in kernel/arch/x86_64/usermode.c ("movq %rsp,%gs:8; movq %gs:0,%rsp"), so the self
 * pointer cannot be at gs:8. Offsets 16..37 follow L05-W08's field list (relayed by L04). The sched
 * fields (current .. need_resched, line 1, RQ line) are PLACEHOLDERS until L05 sends its final list;
 * what is stable is offsets 0 and 8, the struct size and the alignment. */
/* The scheduler side checks these offsets independently: tests/host/percpu-layout (L05-W08, agent/L05-W08-percpu-asserts edeacff3)
 * has its own literal offsets and compiles against this header; it must keep passing when this file changes.
 * Merge order: spinlock (ax/spinlock.h, percpu.h includes it), then the assert branch, then this one. Nothing in the default
 * boot calls ax_percpu_claim/install, so the default kernel writes no GS MSR (it only grows by the 16 KiB static array). */
#ifndef AX_PERCPU_LAYOUT_H
#define AX_PERCPU_LAYOUT_H

/* cache line 0 (hot) */
#define AX_PERCPU_KSTACK_TOP   0    /* u64  ring 0 stack top for SYSCALL entry (TSS.rsp0 is kept equal by the scheduler) */
#define AX_PERCPU_USER_RSP     8    /* u64  SYSCALL scratch: user rsp parked here between swapgs and the stack switch */
#define AX_PERCPU_CURRENT      16   /* ptr  struct ax_thread * running on this CPU (L05) */
#define AX_PERCPU_CPU_INDEX    24   /* u32  0 = BSP, dense, < AX_MAX_CPUS */
#define AX_PERCPU_LAPIC_ID     28   /* u32  APIC id (x2APIC width) */
#define AX_PERCPU_PREEMPT      32   /* s32  preempt_count (L05) */
#define AX_PERCPU_NEED_RESCHED 36   /* u8   (L05) */
#define AX_PERCPU_SELF         40   /* ptr  this struct: "mov %gs:40, %reg" = ax_percpu() */
#define AX_PERCPU_TSS          48   /* ptr  struct ax_tss * of this CPU */
#define AX_PERCPU_ONLINE       56   /* u32  enum ax_cpu_state */
#define AX_PERCPU_FLAGS        60   /* u32  reserved, 0 */

/* cache line 1: scheduler per-CPU state (L05-W08 final list) */
#define AX_PERCPU_SCHED          64
#define AX_PERCPU_IDLE           64 /* ptr  idle thread */
#define AX_PERCPU_SLICE_LEFT     72 /* u64 */
#define AX_PERCPU_LAST_SWITCHES  80 /* u64 */
#define AX_PERCPU_TOTAL_SWITCHES 88 /* u64 */
#define AX_PERCPU_PENDING_UNLOCK 96 /* ptr  lock handed across ax_ctx_switch; the new context releases it with ax_spin_unlock */
#define AX_PERCPU_SAVED_IRQ_FLAGS 104 /* u64 saved rflags/irq state for that hand-off */
#define AX_PERCPU_SWITCH_PREV    112 /* ptr  struct ax_thread * (zombie hand-off) */
#define AX_PERCPU_IDLE_SLEEPING  120 /* u8 */
#define AX_PERCPU_SCHED_SIZE     64 /* the whole line; bytes 121..127 are reserved */

/* cache line 2: run queue on its own line (unused while W08 keeps one global queue) */
#define AX_PERCPU_RQ           128
#define AX_PERCPU_RQ_HEAD      128  /* ptr */
#define AX_PERCPU_RQ_TAIL      136  /* ptr */
#define AX_PERCPU_RQ_READY_N   144  /* u64 */
#define AX_PERCPU_RQ_LOCK      152  /* 16 bytes: room for struct ax_spinlock (8 B, 16 B with AX_SPIN_DEBUG); the sched side
                                     * asserts sizeof(struct ax_spinlock) <= AX_PERCPU_RQ_LOCK_SIZE where it sees both */
#define AX_PERCPU_RQ_LOCK_SIZE 16   /* 168..191 reserved */
#define AX_PERCPU_RQ_SIZE      64

/* cache line 3: address space + room to grow. TLB shootdown uses a global request (W05's design), no per-CPU slots. */
#define AX_PERCPU_ACTIVE_ASPACE 192 /* ptr  struct ax_aspace *: the address space whose root CR3 holds on this CPU (L05 aspace
                                     * switch); remote CPUs read it with relaxed atomic loads */
#define AX_PERCPU_RESERVED1    200  /* 56 bytes, 0 */

#define AX_PERCPU_SIZE         256  /* multiple of 64, so an array of them never shares a cache line */
#define AX_PERCPU_ALIGN        64

/* Why 64: online/shootdown target sets are single u64 bitmasks (no allocation, one atomic op), and
 * 64 * 256 B = 16 KiB of BSS keeps the static array cheap. Raising it means widening those masks. */
#define AX_MAX_CPUS            64

#endif
