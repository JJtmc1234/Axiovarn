/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/sched.h - scheduler core: threads, run queue, context switch, yield, idle.
 * Owner: L05-W08 (T008). Single CPU, cooperative round-robin. Preemption (W09)
 * and the process model (W11) build on the hooks here.
 *
 * Memory: only ax_alloc()/ax_free() from ax/alloc.h. Thread structs and kernel
 * stacks are allocated with them (ax_alloc returns zeroed memory).
 *
 * Locking: single CPU. Every scheduler entry point runs with interrupts
 * disabled (saved/restored internally via ax_sched_irq_save/restore), so it is
 * safe to call from thread context and from a timer-tick handler.
 */
#ifndef AX_SCHED_H
#define AX_SCHED_H

#include <stdint.h>
#include <stddef.h>

#define AX_THREAD_NAME_MAX   16
#define AX_THREAD_KSTACK_SIZE       16384   /* bytes per kernel stack */

enum ax_thread_state {
	AX_THREAD_NEW = 0,   /* created, not yet on a queue (transient) */
	AX_THREAD_READY,     /* on the run queue */
	AX_THREAD_RUNNING,   /* is ax_sched_current() */
	AX_THREAD_BLOCKED,   /* off the run queue until ax_sched_wake() */
	AX_THREAD_ZOMBIE     /* exited; stack freed by the reaper */
};

struct ax_task;          /* process object, defined by the process model (W11) */

struct ax_waiter;                /* W09 wait-queue node (ax/preempt.h), only a pointer is kept here */

struct ax_thread {
	uint64_t rsp;                    /* MUST be first: saved kernel RSP, used by switch asm */
	uint64_t id;                     /* 0 = idle/boot thread */
	enum ax_thread_state state;
	char name[AX_THREAD_NAME_MAX];
	struct ax_task *task;            /* owning process, NULL for pure kernel threads */
	void *kstack;                    /* base of allocation, NULL for the boot/idle thread */
	void (*entry)(void *);
	void *arg;
	int exit_code;
	struct ax_thread *next, *prev;   /* intrusive run queue / zombie list links */
	uint8_t fpu_raw[512 + 64];       /* storage for the FPU/SSE area; use ->fpu (64-byte aligned, XSAVE-ready) */
	uint8_t *fpu;                    /* saved x87/SSE state while the thread is not running (has_user threads) */
	int has_user;                    /* 1: thread owns a user context: FS base + RSP0 are switched */
	uint64_t fs_base;                /* saved user FS base (musl TLS), valid when has_user */
	uint64_t kstack_top;             /* RSP0 value for this thread's kernel stack, set at create */
	int wake_pending;                /* a wake arrived while not BLOCKED: next block() returns at once */
	uint8_t sig_pending;             /* set/cleared by the signal layer (pending & ~blocked != 0); read by block_intr */
	uint8_t intr_ok;                 /* 1 only while inside ax_sched_block_intr's sleep: wake_intr may wake us */
	uint8_t intr_hit;                /* wake_intr woke us: block_intr returns -AX_ERESTARTSYS */
	struct ax_waiter *waiter;        /* owned by waitq (W09); must be NULL when the thread exits */
	int static_mem;                  /* 1: struct and stack are caller-owned, never freed */
	uint64_t switches;               /* times this thread was switched in (diagnostics) */
};

/* Turn the currently executing context into the idle thread (id 0) and
 * initialise the run queue. Call once, early, with interrupts disabled. */
void ax_sched_init(void);

/* Create a kernel thread and make it READY. Returns NULL if out of memory.
 * `entry(arg)` runs on its own kernel stack; returning from it exits the thread. */
struct ax_thread *ax_thread_create(const char *name, void (*entry)(void *), void *arg);

/* Two-step create for callers that must finish initialising the thread (t->task, ax_thread_set_user,
 * ...) before it can possibly run, e.g. when a timer tick can preempt the creator at any moment.
 * ax_thread_create_suspended() allocates but does not queue (state NEW); ax_thread_start() queues it. */
struct ax_thread *ax_thread_create_suspended(const char *name, void (*entry)(void *), void *arg);
void ax_thread_start(struct ax_thread *t);

/* Static variant of the two-step create: initialises `t` (state NEW) without queueing; start with
 * ax_thread_start(). */
struct ax_thread *ax_thread_init_static(struct ax_thread *t, void *stack, size_t stack_size,
                                        const char *name, void (*entry)(void *), void *arg);

/* Same, but with caller-provided memory: nothing is allocated or ever freed. `t` must be
 * zeroed, `stack` must stay valid until the thread has exited. Used by boot tests (no
 * allocator needed) and by early boot threads. */
struct ax_thread *ax_thread_create_static(struct ax_thread *t, void *stack, size_t stack_size,
                                          const char *name, void (*entry)(void *), void *arg);

/* Per-thread arch state that is not saved by ax_ctx_switch. The scheduler stays arch-free and
 * calls these hooks (all optional, NULL = skip) on every switch, only for threads with has_user:
 *   get_fs_base()  : before switching away, saves the current FS base into prev->fs_base
 *   set_fs_base(b) : after choosing next, installs next->fs_base
 *   set_rsp0(top)  : installs next->kstack_top as the ring-3 -> ring-0 stack (TSS.RSP0)
 *   save_fpu(a)    : before switching away, stores x87/SSE state into prev->fpu (FXSAVE on x86-64)
 *   restore_fpu(a) : after the thread resumes (or first runs), loads its ->fpu (FXRSTOR)
 * FPU state is eager and only for has_user threads: the kernel is built -mno-sse and never touches xmm, so
 * kernel threads need no save. The restore runs after the switch, in the incoming thread, after any
 * allocator/reaper work, so nothing in between can disturb it. A new thread starts from the default state
 * (FCW 0x37f, MXCSR 0x1f80, rest 0). Requires CR4.OSFXSR|OSXMMEXCPT and CR0.EM=0 (CPU init); AVX stays off.
 * Bind them to W12's ax_arch_get_fs_base/ax_arch_set_fs_base and the TSS RSP0 setter. */
struct ax_sched_arch_ops {
	uint64_t (*get_fs_base)(void);
	int      (*set_fs_base)(uint64_t base);
	void     (*set_rsp0)(uint64_t kstack_top);
	void     (*save_fpu)(void *area);
	void     (*restore_fpu)(void *area);
};
void ax_sched_set_arch_ops(const struct ax_sched_arch_ops *ops);
/* x86-64 glue (kernel/arch/x86_64/sched_arch.c): binds the hooks to ax_arch_get/set_fs_base and
 * ax_usermode_set_kstack (which also sets TSS.RSP0). Call after ax_gdt_init()/ax_usermode_init(). */
void ax_sched_arch_bind(void);
/* Reset a thread\'s FPU area to the default state (done at creation). */
void ax_thread_fpu_reset(struct ax_thread *t);
/* Record the CPU's MXCSR_MASK (from a boot FXSAVE, bytes 28-31; 0 means 0xFFBF) so fresh FPU areas carry it.
 * FXRSTOR ignores that field; it matters for validating a user-supplied MXCSR (reserved bits). */
void ax_sched_fpu_set_mxcsr_mask(uint32_t mask);
/* fork: give `dst` a copy of `src`'s FPU state. If src is the running thread its live registers are saved
 * first, so the child sees the parent's state at the fork. Call with `dst` not yet started. */
void ax_thread_fpu_clone(struct ax_thread *dst, struct ax_thread *src);
/* x86-64 FXSAVE/FXRSTOR primitives used by the arch glue (kernel/arch/x86_64/sched_arch.c). */
void ax_arch_fpu_save(void *area);
void ax_arch_fpu_restore(void *area);

/* Mark a thread as having a user context (call right after creating it, before it first runs). */
void ax_thread_set_user(struct ax_thread *t, uint64_t initial_fs_base);

/* Give up the CPU; the current thread stays READY (back of queue). If nothing
 * else is READY this returns immediately. */
void ax_sched_yield(void);

/* Terminate the calling thread. Never returns. */
void ax_thread_exit(int code) __attribute__((noreturn));

/* Block the calling thread (state BLOCKED, not on the run queue) and run another.
 * Returns after another context calls ax_sched_wake() on it. */
void ax_sched_block(void);

/* Interruptible block. With IRQs off: if current->sig_pending return -AX_ERESTARTSYS at once (no sleep);
 * else sleep like ax_sched_block() with intr_ok set. Returns -AX_ERESTARTSYS if ax_sched_wake_intr() woke
 * us, else 0 (plain wake, or a stale wake_pending token consumed: like block(), callers must loop on their
 * condition). intr_ok/intr_hit are cleared on EVERY return path. -AX_ERESTARTSYS is kernel-internal and
 * must be converted before reaching user space. Lock order: waitq -> sched only; sched never calls waitq. */
int ax_sched_block_intr(void);

/* Signal wake: if t is BLOCKED inside block_intr (intr_ok) make it READY, set intr_hit, return 1. Otherwise
 * do nothing and return 0: it never sets wake_pending (a running thread sees sig_pending on its next
 * block_intr). IRQ-safe, no allocation.
 *
 * The "interrupt arrives after the waiter is linked but before the thread is BLOCKED" case is NOT closed by a
 * token. On ONE CPU it cannot happen: the waiter code (waitq.c wait_core) runs with IRQs off from the check of
 * w.result to the switch away, so a waker only ever sees the target BLOCKED. On SMP it is closed by the CALLER
 * holding the waitq lock across "check w.result + go BLOCKED" (a block-and-release-lock primitive, see
 * docs/SCHED-BLOCK-UNLOCK.md) while the waker takes the same lock before calling this function.
 * Do not add a wake_pending token here (tests sched.wake-intr-ready-noop / wake-intr-running-noop pin that). */
int ax_sched_wake_intr(struct ax_thread *t);

/* Make a BLOCKED thread READY and return 1. If the thread is not BLOCKED (READY or RUNNING) the wake is
 * remembered (wake_pending) and 0 is returned: the thread's next ax_sched_block() returns immediately
 * instead of sleeping. This closes the check-then-block race when a tick or another context wakes a
 * thread between its condition check and its block. Callers must therefore re-check their condition
 * in a loop after block() (spurious returns are possible). No-op for NULL and the idle thread. */
int ax_sched_wake(struct ax_thread *t);

/* Idle semantics: the idle thread (id 0) is never on the run queue. ax_sched_yield()
 * called from idle runs the READY threads and returns only when idle is picked again,
 * i.e. when every other thread has exited or blocked (round robin gives idle no slot).
 * With nothing READY it returns at once.
 *
 * Idle loop body for the idle thread: runs other threads, halts when none.
 * Does not return. Call from the boot context after creating the first threads. */
void ax_sched_idle(void) __attribute__((noreturn));

struct ax_thread *ax_sched_current(void);
struct ax_thread *ax_sched_idle_thread(void);
size_t ax_sched_ready_count(void);
uint64_t ax_sched_switch_count(void);   /* total context switches */

/* Free stacks/structs of exited threads. Called by the scheduler itself; exposed for tests. */
void ax_sched_reap(void);

/* --- arch layer (kernel/sched/switch.c) --- */
/* Save callee-saved regs on the old stack, store RSP into *old_rsp, load new_rsp, restore, ret. */
void ax_ctx_switch(uint64_t *old_rsp, uint64_t new_rsp);
/* Prepare a fresh stack so that switching to the returned RSP starts entry(arg). */
uint64_t ax_ctx_prepare(void *stack_base, size_t stack_size, void (*entry)(void *), void *arg);

/* Interrupt-flag save/restore. Real on x86-64; no-ops when AX_HOST_TEST is defined. */
#ifdef AX_HOST_TEST
static inline uint64_t ax_sched_irq_save(void) { return 0; }
static inline void ax_sched_irq_restore(uint64_t f) { (void)f; }
static inline void ax_sched_halt(void) { }
#else
static inline uint64_t ax_sched_irq_save(void)
{ uint64_t f; __asm__ volatile("pushfq; cli; popq %0" : "=r"(f) : : "memory"); return f; }
static inline void ax_sched_irq_restore(uint64_t f)
{ if (f & 0x200) __asm__ volatile("sti" : : : "memory"); }
static inline void ax_sched_halt(void) { __asm__ volatile("sti; hlt; cli" : : : "memory"); }
#endif

#endif
