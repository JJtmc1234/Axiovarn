<!-- SPDX-License-Identifier: MIT -->
# Spinlocks (ax/spinlock.h)

Owner L04-W04, task T034. Header: `kernel/include/ax/spinlock.h`. Status: HOST-TESTED (tests/host/spinlock/run.sh), not run in QEMU, not used by any kernel code yet (W07's audit decides where).

## Design
Fair ticket lock: `next` (ticket dispenser) and `owner` (ticket being served), both 32 bit. `lock` takes a ticket with `__atomic_fetch_add` and spins with `pause` until `owner` equals it (acquire). `unlock` stores `owner+1` with release. `trylock` CASes `next` from `owner` to `owner+1` and never queues. Strict FIFO.

`AX_ARCH_ENABLE_SMP` (default 0): when 0, lock/unlock/trylock touch no shared state (compiler barrier only); the irqsave variants still disable interrupts, so they remain correct on one CPU. `AX_SPIN_DEBUG` (default off): owner field, recursion check (also UP), `ax_spin_assert_held`, and a watchdog (`AX_SPIN_LIMIT` spins, default 2^28) that calls the kernel-provided `ax_spin_deadlock(lock)` (noreturn).

## API
`ax_spin_init`, `AX_SPINLOCK_INIT`, `ax_spin_lock`, `ax_spin_unlock`, `ax_spin_trylock` (1 = acquired), `ax_spin_lock_irqsave(l, &flags)`, `ax_spin_unlock_irqrestore(l, flags)`, `ax_spin_trylock_irqsave(l, &flags)` (1 = held with IRQs off; 0 = IRQs restored), `ax_spin_assert_held`.

## Rules
1. A lock that an interrupt handler also takes must be taken with `irqsave` in thread context. Plain `ax_spin_lock` in thread context plus the same lock in an ISR on the same CPU deadlocks at once.
2. An ISR may use plain `ax_spin_lock` if every thread-context user uses `irqsave`.
3. `irqsave` nests: each call keeps the flags it found, so an inner restore does not enable interrupts the outer one disabled. Release in reverse order.
4. Never sleep or schedule while holding a lock. Locks are not recursive.
5. Code protected today only by disabling interrupts (`ax_sched_irq_save`) is correct on one CPU and needs a lock on SMP.

## Lock order (placeholder until W07's audit)
Level 1 scheduler runqueue/waitq, 2 memory manager (pmm, heap, aspace), 3 device and irq tables, 4 log/console. Take lower levels first, release in reverse. Same-level locks together only in address order.

## Test evidence (host, this machine)
Host: SMP 24 checks, UP 9, debug 10+10, ASan/UBSan/TSan. Negative control (lock compiled out) usually loses increments: 19 to 20 of 20 trials per run (once 19, usually 20), never 0. Kernel QEMU evidence: see the commit message of the suite commit (tests/qemu/spinlock.sh).
