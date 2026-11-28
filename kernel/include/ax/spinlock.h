/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/spinlock.h - ticket spinlock with optional interrupt-flag save (T034, L04-W04).
 *
 * Config:
 *   AX_ARCH_ENABLE_SMP   0 (default) or 1. With 0 the lock/unlock/trylock
 *                        operations touch no shared state and compile to a compiler
 *                        barrier: on one CPU the only competitor is an interrupt
 *                        handler, and the irqsave variants keep that out by disabling
 *                        interrupts. The *irqsave variants always disable interrupts.
 *   AX_SPIN_DEBUG        off by default. Adds an owner field, a lock/unlock recursion
 *                        check (also on UP), ax_spin_assert_held(), and a deadlock
 *                        watchdog: after AX_SPIN_LIMIT spins (default 1<<28) in SMP
 *                        builds it calls ax_spin_deadlock(lock), which the kernel must
 *                        provide (noreturn, prints the lock address, panics).
 *                        Debug owner: dbg_owner is non-zero while the lock is held and 0
 *                        when free. Its value is __builtin_return_address(0) of the
 *                        function that CONTAINS the lock call (the lock helpers are
 *                        always_inline), a hint for a debugger, not the call site, and
 *                        not a CPU id. So ax_spin_assert_held() only means "held by
 *                        SOMEONE", not "held by this CPU". Accesses are relaxed atomics
 *                        in SMP builds. A per-CPU owner id can replace it once percpu.h
 *                        lands.
 *                        struct ax_spinlock has a different size with AX_SPIN_DEBUG:
 *                        every translation unit of one build must agree.
 *   AX_HOST_TEST         the interrupt flag helpers are replaced by hooks the test
 *                        supplies: uint64_t ax_spin_hook_irq_save(void) and
 *                        void ax_spin_hook_irq_restore(uint64_t).
 *
 * Properties (SMP builds):
 *   - Fair: strict FIFO ticket order (tested with 3 waiting threads).
 *   - Not recursive. Taking a lock you hold deadlocks (reported under AX_SPIN_DEBUG).
 *   - Acquire on lock, release on unlock via __atomic builtins. No allocation.
 *   - ticket counters are 32 bit; trylock is exposed to an ABA only after 2^32
 *     acquisitions of the same lock between its two loads (not a practical concern).
 *
 * RULES (read before use):
 *   1. Data that an interrupt handler also touches must be taken with the irqsave
 *      variant in thread context. A plain ax_spin_lock held in thread context while an
 *      ISR on the same CPU takes the same lock is an instant deadlock.
 *      "Thread context must use irqsave" whenever an ISR can take the lock.
 *   2. An ISR may use plain ax_spin_lock (interrupts are already off in it) as long as
 *      every thread-context user of that lock uses irqsave.
 *   3. irqsave nests: each call stores the previous flags, so inner unlock_irqrestore
 *      does not re-enable interrupts that the outer one disabled. Restore in reverse
 *      order (LIFO) of acquisition.
 *   4. Never sleep, yield, or call anything that can schedule while holding a lock,
 *      EXCEPT the run-queue lock handed over by schedule() AND the one lock a caller
 *      passes to ax_sched_block_unlock() (the global waitq lock); see HAND-OFF.
 *   5. Code that is today protected only by "disable interrupts" (ax_sched_irq_save)
 *      is correct on one CPU; on SMP it also needs a lock. Replace it with
 *      ax_spin_lock_irqsave(&lock, &f) where it guards shared data. The audit (W07)
 *      decides where.
 *
 * HAND-OFF (scheduler). The run-queue lock (1b) is held ACROSS ax_ctx_switch(): the old
 * context takes it, switches, and the NEW context releases it on the same CPU. The ticket
 * state {next, owner} does not care who unlocks, so this is legal with exactly this pairing.
 * Yield path:
 *     old context A:  ax_spin_lock_irqsave(&rq, &f);   ... ax_ctx_switch(...)
 *     new context B:  ax_spin_handoff_release(&rq);     (IF stays 0; no irq restore here)
 *     A, when resumed: ax_spin_irq_restore(f);          (ONLY this, NEVER unlock_irqrestore:
 *                                                        that would unlock a second time)
 * Block path (ax_sched_block_unlock): ONE more lock, the global waitq lock (1a), is handed
 * over across the same switch via the scheduler's pending_unlock slot:
 *     sleeper:  ax_spin_lock_irqsave(&waitq, &f);  ... ax_sched_block_unlock(&waitq)
 *               inside it rq is taken with PLAIN ax_spin_lock (IF is already 0); only the
 *               waitq lock carries the caller's flags f
 *     new context: releases rq (1b) FIRST, then the waitq lock (1a), both with
 *               ax_spin_handoff_release (never unlock_irqrestore)
 *     sleeper, when resumed: ax_spin_irq_restore(f) only; unlock_irqrestore on NEITHER lock.
 * Exactly ONE non-rq lock can be handed over (one pending_unlock slot).
 * NO-SWITCH RETURNS: if schedule() decides not to switch (nothing else to run, or next ==
 * prev, e.g. idle calling block/yield), the SAME context releases the lock(s) itself, in the
 * same order (rq, then waitq), and then restores interrupts with ax_spin_irq_restore(f).
 * A brand-new thread's entry must unlock FIRST and only then enable interrupts (restore
 * 0x200), never the other way round. ax_spin_handoff_release == ax_spin_unlock_keep_irq ==
 * plain ax_spin_unlock (they never touch the interrupt flag); the names exist so the
 * pairing is greppable. AX_SPIN_DEBUG keeps no per-context owner, so it accepts a hand-off.
 *
 * BUILD NOTES.
 *   - On UP builds (AX_ARCH_ENABLE_SMP=0) a plain ax_spin_lock is a silent no-op, so a user
 *     that wrongly uses plain lock for IRQ-shared data is hidden. UP QEMU runs of lock-using
 *     code should build with AX_SPIN_DEBUG so recursion is at least caught.
 *   - AX_ARCH_ENABLE_SMP and AX_SPIN_DEBUG are BUILD-WIDE: struct ax_spinlock changes size
 *     with AX_SPIN_DEBUG, so every translation unit must agree. A lock field in a public
 *     struct therefore is an ABI break for anything that embeds it.
 *   - Watchdog: AX_SPIN_LIMIT defaults to 1<<28 pause iterations, which is seconds to over
 *     10 s (longer under sanitizers or KVM PAUSE exits); tests override it (about 1<<24).
 *     It reports the holder hint (dbg_owner). It does not catch a lost wakeup.
 *   - Later (after per-CPU data exists): store the owner CPU and a per-CPU locks-held count
 *     so schedule() can assert "exactly the run-queue lock, this CPU, IF=0".
 *
 * LOCK ORDER (placeholder; the audit in docs/smp-lock-audit.md supplies the real one once
 * approved: fs -> waitq -> run-queue -> aspace/kstack/mmio/dma -> heap -> pmm; irq -> ioapic;
 * leaves: rng, pci cfg, rtc, console/serial). Take lower levels first, release in reverse:
 *   level 1a  the GLOBAL waitq lock (all wait queues, wait_bind slots, timed list)
 *   level 1b  run-queue lock. waitq-then-runqueue nesting is REQUIRED: waiter_finish takes
 *             the waitq lock and then ax_sched_wake takes the run-queue lock.
 *   above 1a  proc / tty / fs locks are taken before 1a, never while holding 1a or 1b
 *   level 2   memory manager (pmm, heap, address space)
 *   level 3   device and irq tables
 *   level 4   log / console (taken last, may be taken from anywhere incl. panic paths)
 * Two locks at the same level must not be held together unless ordered by address.
 */
#ifndef AX_SPINLOCK_H
#define AX_SPINLOCK_H

#include <stdint.h>

#ifndef AX_ARCH_ENABLE_SMP
#define AX_ARCH_ENABLE_SMP 0
#endif
#ifndef AX_SPIN_LIMIT
#define AX_SPIN_LIMIT (1ull << 28)
#endif

#if defined(__GNUC__)
#define AX_SPIN_INLINE static inline __attribute__((always_inline))
#else
#define AX_SPIN_INLINE static inline
#endif

struct ax_spinlock {
    uint32_t next;   /* next ticket to hand out */
    uint32_t owner;  /* ticket now being served */
#ifdef AX_SPIN_DEBUG
    uintptr_t dbg_owner;  /* non-zero while held; see "debug owner" in the header comment */
#endif
};

#ifdef AX_SPIN_DEBUG
#define AX_SPINLOCK_INIT { 0, 0, 0 }
/* Provided by the kernel when AX_SPIN_DEBUG is set. Does not return. */
void ax_spin_deadlock(const struct ax_spinlock *lock) __attribute__((noreturn));
/* TEST ONLY: if non-NULL, ax_spin_deadlock() calls it after printing the report and BEFORE
 * panicking. The hook must not return normally (a test jumps out of it); if it does return,
 * the kernel panics as usual. Never set in production code. */
extern void (*ax_spin_test_hook)(const struct ax_spinlock *lock);
#else
#define AX_SPINLOCK_INIT { 0, 0 }
#endif

/* ---- interrupt flag helpers ---- */
#ifdef AX_HOST_TEST
uint64_t ax_spin_hook_irq_save(void);
void ax_spin_hook_irq_restore(uint64_t flags);
AX_SPIN_INLINE uint64_t ax_spin_irq_save(void) { return ax_spin_hook_irq_save(); }
AX_SPIN_INLINE void ax_spin_irq_restore(uint64_t f) { ax_spin_hook_irq_restore(f); }
#else
AX_SPIN_INLINE uint64_t ax_spin_irq_save(void)
{
    uint64_t f;
    __asm__ volatile("pushfq; cli; popq %0" : "=r"(f) : : "memory");
    return f;
}
AX_SPIN_INLINE void ax_spin_irq_restore(uint64_t f)
{
    if (f & 0x200) __asm__ volatile("sti" : : : "memory");  /* IF was set */
}
#endif

AX_SPIN_INLINE void ax_spin_relax(void)
{
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#else
    __asm__ volatile("" : : : "memory");
#endif
}

/* Non-zero debug owner hint; see "Debug owner" above. */
#define AX_SPIN_CALLER() ((uintptr_t)__builtin_return_address(0) ? (uintptr_t)__builtin_return_address(0) : 1)
#ifdef AX_SPIN_DEBUG
#if AX_ARCH_ENABLE_SMP
#define AX_SPIN_DBG_GET(l)    __atomic_load_n(&(l)->dbg_owner, __ATOMIC_RELAXED)
#define AX_SPIN_DBG_SET(l, v) __atomic_store_n(&(l)->dbg_owner, (v), __ATOMIC_RELAXED)
#else
#define AX_SPIN_DBG_GET(l)    ((l)->dbg_owner)
#define AX_SPIN_DBG_SET(l, v) ((l)->dbg_owner = (v))
#endif
#endif
#define AX_SPIN_COMPILER_BARRIER() __asm__ volatile("" : : : "memory")

AX_SPIN_INLINE void ax_spin_init(struct ax_spinlock *l)
{
    l->next = 0;
    l->owner = 0;
#ifdef AX_SPIN_DEBUG
    AX_SPIN_DBG_SET(l, 0);
#endif
}

/* ---- lock / unlock / trylock ---- */
AX_SPIN_INLINE void ax_spin_lock(struct ax_spinlock *l)
{
#if AX_ARCH_ENABLE_SMP
    uint32_t ticket = __atomic_fetch_add(&l->next, 1, __ATOMIC_RELAXED);
#ifdef AX_SPIN_DEBUG
    uint64_t spins = 0;
#endif
    while (__atomic_load_n(&l->owner, __ATOMIC_ACQUIRE) != ticket) {
        ax_spin_relax();
#ifdef AX_SPIN_DEBUG
        if (++spins > AX_SPIN_LIMIT) ax_spin_deadlock(l);
#endif
    }
#else
    (void)l;
#ifdef AX_SPIN_DEBUG
    if (AX_SPIN_DBG_GET(l)) ax_spin_deadlock(l);  /* UP: re-locking a held lock can only deadlock */
#endif
    AX_SPIN_COMPILER_BARRIER();
#endif
#ifdef AX_SPIN_DEBUG
    AX_SPIN_DBG_SET(l, AX_SPIN_CALLER());
#endif
}

/* Returns 1 with the lock held, 0 if it is held or has waiters (never queues). */
AX_SPIN_INLINE int ax_spin_trylock(struct ax_spinlock *l)
{
#if AX_ARCH_ENABLE_SMP
    uint32_t o = __atomic_load_n(&l->owner, __ATOMIC_ACQUIRE);
    uint32_t expect = o;
    if (!__atomic_compare_exchange_n(&l->next, &expect, o + 1, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        return 0;
#else
    (void)l;
#ifdef AX_SPIN_DEBUG
    if (AX_SPIN_DBG_GET(l)) return 0;
#endif
    AX_SPIN_COMPILER_BARRIER();
#endif
#ifdef AX_SPIN_DEBUG
    AX_SPIN_DBG_SET(l, AX_SPIN_CALLER());
#endif
    return 1;
}

AX_SPIN_INLINE void ax_spin_unlock(struct ax_spinlock *l)
{
#ifdef AX_SPIN_DEBUG
    if (!AX_SPIN_DBG_GET(l)) ax_spin_deadlock(l);  /* unlock of a lock that is not held */
    AX_SPIN_DBG_SET(l, 0);
#endif
#if AX_ARCH_ENABLE_SMP
    /* Only the holder writes owner, so a relaxed read of our own value is enough. */
    __atomic_store_n(&l->owner, __atomic_load_n(&l->owner, __ATOMIC_RELAXED) + 1, __ATOMIC_RELEASE);
#else
    (void)l;
    AX_SPIN_COMPILER_BARRIER();
#endif
}

/* Debug only: reports (ax_spin_deadlock) if NO ONE holds the lock; it cannot tell which CPU
 * holds it. No-op without AX_SPIN_DEBUG. */
AX_SPIN_INLINE void ax_spin_assert_held(const struct ax_spinlock *l)
{
#ifdef AX_SPIN_DEBUG
    if (!AX_SPIN_DBG_GET(l)) ax_spin_deadlock(l);
#else
    (void)l;
#endif
}

/* Hand-off pairing for the scheduler (see HAND-OFF above). Neither touches interrupts. */
AX_SPIN_INLINE void ax_spin_unlock_keep_irq(struct ax_spinlock *l) { ax_spin_unlock(l); }
AX_SPIN_INLINE void ax_spin_handoff_release(struct ax_spinlock *l) { ax_spin_unlock(l); }

/* ---- interrupt-saving variants ---- */
AX_SPIN_INLINE void ax_spin_lock_irqsave(struct ax_spinlock *l, uint64_t *flags)
{
    *flags = ax_spin_irq_save();
    ax_spin_lock(l);
}
AX_SPIN_INLINE void ax_spin_unlock_irqrestore(struct ax_spinlock *l, uint64_t flags)
{
    ax_spin_unlock(l);
    ax_spin_irq_restore(flags);
}
/* Returns 1 with the lock held and interrupts disabled (flags set), or 0 with
 * interrupts restored and the lock untouched. */
AX_SPIN_INLINE int ax_spin_trylock_irqsave(struct ax_spinlock *l, uint64_t *flags)
{
    uint64_t f = ax_spin_irq_save();
    if (ax_spin_trylock(l)) { *flags = f; return 1; }
    ax_spin_irq_restore(f);
    return 0;
}

#endif
