/* SPDX-License-Identifier: GPL-3.0-only */
/* Scheduler core: run queue, yield, block/wake, idle, exit+reap. L05-W08.
 * Pure FIFO round-robin on one CPU. All entry points run with IRQs off. */
#include <ax/sched.h>
#include <ax/alloc.h>
#include <ax/errno_internal.h>
#include <ax/log.h>

/* The allocator (T005) may not exist yet: reference it weakly so the scheduler links and
 * works with ax_thread_create_static() alone. ax_thread_create() fails (NULL) without it. */
#pragma weak ax_alloc
#pragma weak ax_free

static struct ax_thread idle_thread;           /* the boot context becomes this */
static struct ax_thread *current;
static struct ax_thread *rq_head, *rq_tail;    /* READY queue */
static struct ax_thread *zombies;              /* exited, awaiting reap (singly linked via next) */
static const struct ax_sched_arch_ops *arch_ops;
static size_t ready_n;
static uint64_t next_id = 1;
static uint64_t total_switches;

static void rq_push(struct ax_thread *t)
{
	t->state = AX_THREAD_READY;
	t->next = NULL; t->prev = rq_tail;
	if (rq_tail) rq_tail->next = t; else rq_head = t;
	rq_tail = t;
	ready_n++;
}

static struct ax_thread *rq_pop(void)
{
	struct ax_thread *t = rq_head;
	if (!t) return NULL;
	rq_head = t->next;
	if (rq_head) rq_head->prev = NULL; else rq_tail = NULL;
	t->next = t->prev = NULL;
	ready_n--;
	return t;
}

static uint32_t fpu_mxcsr_mask = 0xFFBF;       /* CPU-reported MXCSR_MASK (0 from FXSAVE means 0xFFBF) */
void ax_sched_fpu_set_mxcsr_mask(uint32_t m) { fpu_mxcsr_mask = m ? m : 0xFFBFu; }

void ax_thread_fpu_reset(struct ax_thread *t)
{
	t->fpu = (uint8_t *)(((uintptr_t)t->fpu_raw + 63) & ~(uintptr_t)63);
	for (int i = 0; i < 512; i++) t->fpu[i] = 0;
#ifndef AX_SCHED_TEST_BAD_FPU_DEFAULT     /* negative control only: wrong FCW default */
	t->fpu[0] = 0x7f; t->fpu[1] = 0x03;                  /* FCW = 0x037f */
#else
	t->fpu[0] = 0x7f; t->fpu[1] = 0x02;                  /* FCW = 0x027f (wrong) */
#endif
	for (int i = 0; i < 4; i++) t->fpu[28 + i] = (uint8_t)(fpu_mxcsr_mask >> (8 * i));   /* MXCSR_MASK */
	t->fpu[24] = 0x80; t->fpu[25] = 0x1f;                /* MXCSR = 0x1f80 */
}

void ax_thread_fpu_clone(struct ax_thread *dst, struct ax_thread *src)
{
	if (!dst || !src) return;
	uint64_t f = ax_sched_irq_save();
	if (!dst->fpu) ax_thread_fpu_reset(dst);
	if (src == current && src->has_user && arch_ops && arch_ops->save_fpu) arch_ops->save_fpu(src->fpu);
	for (int i = 0; i < 512; i++) dst->fpu[i] = src->fpu[i];
	ax_sched_irq_restore(f);
}

static void copy_name(char *dst, const char *src)
{
	size_t i = 0;
	for (; src && src[i] && i < AX_THREAD_NAME_MAX - 1; i++) dst[i] = src[i];
	dst[i] = 0;
}

void ax_sched_set_arch_ops(const struct ax_sched_arch_ops *ops) { arch_ops = ops; }

void ax_thread_set_user(struct ax_thread *t, uint64_t initial_fs_base)
{
	if (!t) return;
	t->has_user = 1;
	t->fs_base = initial_fs_base;
}

void ax_sched_init(void)
{
	idle_thread.id = 0;
	ax_thread_fpu_reset(&idle_thread);
	copy_name(idle_thread.name, "idle");
	idle_thread.state = AX_THREAD_RUNNING;
	current = &idle_thread;
	rq_head = rq_tail = NULL; zombies = NULL;
	ready_n = 0; next_id = 1; total_switches = 0;
}

struct ax_thread *ax_thread_create_suspended(const char *name, void (*entry)(void *), void *arg)
{
	if (!ax_alloc) return NULL;
	struct ax_thread *t = ax_alloc(sizeof *t);
	if (!t) return NULL;
	t->kstack = ax_alloc(AX_THREAD_KSTACK_SIZE);
	if (!t->kstack) { ax_free(t); return NULL; }
	t->entry = entry; t->arg = arg;
	copy_name(t->name, name);
	t->rsp = ax_ctx_prepare(t->kstack, AX_THREAD_KSTACK_SIZE, entry, arg);
	t->kstack_top = ((uint64_t)(uintptr_t)t->kstack + AX_THREAD_KSTACK_SIZE) & ~15ULL;
	ax_thread_fpu_reset(t);
	uint64_t f = ax_sched_irq_save();
	t->id = next_id++;
	t->state = AX_THREAD_NEW;
#ifdef AX_SCHED_TEST_QUEUE_ON_CREATE  /* negative control for the QEMU selftest only */
	rq_push(t);
#endif
	ax_sched_irq_restore(f);
	return t;
}

void ax_thread_start(struct ax_thread *t)
{
	if (!t) return;
	uint64_t f = ax_sched_irq_save();
	if (t->state == AX_THREAD_NEW) rq_push(t);
	ax_sched_irq_restore(f);
}

struct ax_thread *ax_thread_create(const char *name, void (*entry)(void *), void *arg)
{
	struct ax_thread *t = ax_thread_create_suspended(name, entry, arg);
	ax_thread_start(t);
	return t;
}

struct ax_thread *ax_thread_init_static(struct ax_thread *t, void *stack, size_t stack_size,
                                        const char *name, void (*entry)(void *), void *arg)
{
	if (!t || !stack || stack_size < 512) return NULL;
	t->static_mem = 1;
	t->kstack = stack;
	t->entry = entry; t->arg = arg;
	copy_name(t->name, name);
	t->rsp = ax_ctx_prepare(stack, stack_size, entry, arg);
	t->kstack_top = ((uint64_t)(uintptr_t)stack + stack_size) & ~15ULL;
	ax_thread_fpu_reset(t);
	uint64_t f = ax_sched_irq_save();
	t->id = next_id++;
	t->state = AX_THREAD_NEW;
#ifdef AX_SCHED_TEST_QUEUE_ON_CREATE  /* negative control for the QEMU selftest only */
	rq_push(t);
#endif
	ax_sched_irq_restore(f);
	return t;
}

struct ax_thread *ax_thread_create_static(struct ax_thread *t, void *stack, size_t stack_size,
                                          const char *name, void (*entry)(void *), void *arg)
{
	t = ax_thread_init_static(t, stack, stack_size, name, entry, arg);
	ax_thread_start(t);
	return t;
}

void ax_sched_reap(void)
{
	/* A zombie's stack cannot be freed while it is running, so exit() queues it
	 * and the next thread to run (never the zombie itself) frees it here. */
	struct ax_thread *z = zombies;
	zombies = NULL;
	while (z) {
		struct ax_thread *n = z->next;
		if (!z->static_mem) { ax_free(z->kstack); ax_free(z); }
		z = n;
	}
}

/* Switch away from `current`, which the caller already put in the right state
 * (READY and queued, BLOCKED, or ZOMBIE). Caller holds IRQs off. */
static void schedule(void)
{
	struct ax_thread *prev = current;
	struct ax_thread *next = rq_pop();
	if (!next) {
		if (prev->state == AX_THREAD_RUNNING || prev->state == AX_THREAD_READY)
			return;                 /* nothing else to run; keep going */
		next = &idle_thread;            /* prev blocked/exited: idle takes over */
	}
	if (next == prev) { prev->state = AX_THREAD_RUNNING; return; }
	if (prev == &idle_thread && prev->state == AX_THREAD_RUNNING)
		prev->state = AX_THREAD_READY;   /* idle is runnable but never queued */
	next->state = AX_THREAD_RUNNING;
	next->switches++;
	total_switches++;
	if (arch_ops) {
		if (prev->has_user && arch_ops->get_fs_base) prev->fs_base = arch_ops->get_fs_base();
		if (next->has_user) {
			if (arch_ops->set_fs_base) arch_ops->set_fs_base(next->fs_base);
			if (arch_ops->set_rsp0) arch_ops->set_rsp0(next->kstack_top);
		}
	}
#ifndef AX_SCHED_TEST_NO_FPU_SAVE    /* negative control for the selftests only */
	if (arch_ops && prev->has_user && arch_ops->save_fpu) arch_ops->save_fpu(prev->fpu);
#endif
	current = next;
	ax_ctx_switch(&prev->rsp, next->rsp);
	/* Resumed here, as `prev`, some time later. Reap first (it may call into the allocator), restore
	 * our FPU state last so nothing in between can disturb it. */
	ax_sched_reap();
	if (arch_ops && current->has_user && arch_ops->restore_fpu) arch_ops->restore_fpu(current->fpu);
}

void ax_sched_thread_begin(void)
{
	/* First run of a new thread: we got here through ax_ctx_switch inside some
	 * other thread's schedule() with IRQs off. Finish what schedule() would do. */
	ax_sched_reap();
	if (arch_ops && current->has_user && arch_ops->restore_fpu) arch_ops->restore_fpu(current->fpu);
	ax_sched_irq_restore(0x200);    /* new threads start with IRQs enabled */
}

void ax_sched_yield(void)
{
	uint64_t f = ax_sched_irq_save();
	struct ax_thread *me = current;
	if (me != &idle_thread && ready_n) rq_push(me);   /* idle is never queued */
	else if (me == &idle_thread && !ready_n) { ax_sched_irq_restore(f); return; }
	schedule();
	ax_sched_irq_restore(f);
}

void ax_sched_block(void)
{
	uint64_t f = ax_sched_irq_save();
	if (current->wake_pending) {           /* a wake raced ahead of us: consume it, do not sleep */
		current->wake_pending = 0;
		ax_sched_irq_restore(f);
		return;
	}
	current->state = AX_THREAD_BLOCKED;
	schedule();
	ax_sched_irq_restore(f);
}

int ax_sched_wake(struct ax_thread *t)
{
	int woke = 0;
	uint64_t f = ax_sched_irq_save();
	if (t && t != &idle_thread) {
		if (t->state == AX_THREAD_BLOCKED) { rq_push(t); woke = 1; }
		#ifndef AX_SCHED_TEST_NO_PENDING     /* negative control for the QEMU selftest only */
		else if (t->state == AX_THREAD_READY || t->state == AX_THREAD_RUNNING) t->wake_pending = 1;
#endif
	}
	ax_sched_irq_restore(f);
	return woke;
}

int ax_sched_block_intr(void)
{
	uint64_t f = ax_sched_irq_save();
	int rc = 0;
	if (current->sig_pending) {            /* checked with IRQs off: a signal cannot slip in before we sleep */
		rc = -AX_ERESTARTSYS;
	} else if (current->wake_pending) {    /* stale plain-wake token: consume, return 0 (caller re-checks) */
		current->wake_pending = 0;
	} else {
		current->intr_hit = 0;
#ifndef AX_SCHED_TEST_STALE_INTR           /* negative control only: leaves intr_ok set after the sleep */
		current->intr_ok = 1;
		current->state = AX_THREAD_BLOCKED;
		schedule();
		current->intr_ok = 0;
#else
		current->intr_ok = 1;
		current->state = AX_THREAD_BLOCKED;
		schedule();
#endif
		if (current->intr_hit) rc = -AX_ERESTARTSYS;
	}
	current->intr_hit = 0;
	ax_sched_irq_restore(f);
	return rc;
}

int ax_sched_wake_intr(struct ax_thread *t)
{
	int woke = 0;
	uint64_t f = ax_sched_irq_save();
	if (t && t != &idle_thread && t->state == AX_THREAD_BLOCKED
#ifndef AX_SCHED_TEST_WAKE_INTR_ANY      /* negative control only: drop the intr_ok condition */
	    && t->intr_ok
#endif
	    ) {
		t->intr_ok = 0;
		t->intr_hit = 1;
		rq_push(t);
		woke = 1;
	}
	ax_sched_irq_restore(f);
	return woke;
}

#ifdef AX_HOST_TEST
void (*ax_sched_test_panic_hook)(struct ax_thread *t);   /* host-test only: called instead of ax_panic */
#endif

void ax_thread_exit(int code)
{
	(void)ax_sched_irq_save();       /* never restored: this thread is gone */
	struct ax_thread *me = current;
#ifndef AX_SCHED_TEST_NO_WAITER_CHECK       /* negative control only */
	if (me->waiter) {
#ifdef AX_HOST_TEST
		if (ax_sched_test_panic_hook) ax_sched_test_panic_hook(me);   /* host test records instead of aborting */
		else
#endif
		ax_panic("ax_thread_exit: thread %lu still linked on a wait queue", (unsigned long)me->id);
	}
#endif
	me->exit_code = code;
	me->state = AX_THREAD_ZOMBIE;
	me->next = zombies; zombies = me;
	schedule();
	for (;;) ax_sched_halt();        /* not reached: a zombie is never rescheduled */
}

void ax_sched_idle(void)
{
	for (;;) {
		ax_sched_yield();                 /* runs any READY thread, returns when idle is picked again */
		uint64_t f = ax_sched_irq_save();
		if (!ready_n) ax_sched_halt();    /* sti;hlt;cli: sleep until an interrupt */
		ax_sched_irq_restore(f);
	}
}

struct ax_thread *ax_sched_current(void)      { return current; }
struct ax_thread *ax_sched_idle_thread(void)  { return &idle_thread; }
size_t ax_sched_ready_count(void)             { return ready_n; }
uint64_t ax_sched_switch_count(void)          { return total_switches; }
