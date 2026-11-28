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
 *   4. Never sleep, yield, or call anything that can schedule while holding a lock.
 *   5. Code that is today protected only by "disable interrupts" (ax_sched_irq_save)
 *      is correct on one CPU; on SMP it also needs a lock. Replace it with
 *      ax_spin_lock_irqsave(&lock, &f) where it guards shared data. The audit (W07)
 *      decides where.
 *
 * LOCK ORDER (placeholder levels; W07's audit supplies the real order). Always take
 * locks from lower to higher level, release in reverse:
 *   level 1  scheduler runqueue / waitq locks
 *   level 2  memory manager (pmm, heap, address space)
 *   level 3  device and irq tables
 *   level 4  log / console (taken last, may be taken from anywhere incl. panic paths)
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
