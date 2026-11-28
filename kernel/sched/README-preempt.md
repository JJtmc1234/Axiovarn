<!-- SPDX-License-Identifier: MIT -->
# Preemption, wait queues, sleep, interruptible waits (L05-W09)

Files: `preempt.c` (tick hook, slices, preempt disable/enable, user-return hook), `waitq.c` (wait queues, timed and
interruptible waits, `wait_cond`), `preempt_selftest.c` (QEMU only, `-DAX_PREEMPT_SELFTEST`).
API contract and the per-function rules: the comment block at the top of `kernel/include/ax/preempt.h`.
`Makefile.inc` self-enables these files when `kernel/arch/x86_64/time.c` (L04) exists.

## Concurrency model: ONE CPU, IRQ-off is the lock

All wait queue, timed-list and `thread->waiter` state is protected by disabling interrupts
(`ax_sched_irq_save/restore`, nestable). There are **no spinlocks**. **SMP locking is not designed**: a second CPU
would need a real lock around every list in `waitq.c`, a per-CPU current thread and run queue in the scheduler, and
IPI-based wakeups. Do not bring up an AP without that work. Lock order is waitq -> sched; the scheduler never calls
into waitq. Nothing may block while `ax_preempt_disable()` is in effect.

## Signals (phase 1)

`AX_WAITF_INTR` waits end with `-AX_ERESTARTSYS` (kernel-internal, never user-visible) on a pending unblocked signal
or `ax_waitq_interrupt()`; `AX_WAITF_FATAL` waits end only on `ax_waitq_interrupt(t, 1)`. Delivery to ring 3 is NOT in
this directory (process/signal layer, W11/W12).

**Phase-1 limitation of the user-return hook (`ax_sched_set_user_return_hook`):** it runs in the timer ISR with IF=0
on a ring-3 frame. There are no demand-paged user stacks yet, so the hook's copy of the signal frame to user memory
must be a **non-sleeping** copy; if it fails the hook must force SIGSEGV (it cannot fault the page in and cannot
block). Syscall-exit delivery is separate and not affected.

## What is tested, and how (labels are literal)

| Claim | Status |
|---|---|
| List/timeout/interrupt/cond logic, 95 checks, scheduler stubbed (`tests/host/sched/test_preempt.c`) | HOST-TESTED |
| Same code on W08's real scheduler with real context switches, 28 checks (`test_waitq_real.c`) | HOST-TESTED |
| Tick preemption, sleep, timeouts, slice rates, preempt disable/enable (`tests/qemu/preempt.sh`) | QEMU-TESTED (KVM, x2APIC) |
| Wake and interrupt from a NON-timer IRQ (self-IPI), `ax_waitq_wait_cond_ms` bounds | QEMU-TESTED, negative control `preempt.sh noproducer` (rc 35) |
| Ring-0 tick with a pending signal does not call the user-return hook | QEMU-TESTED |
| User-return hook called for a ring-3 frame, after the yield | HOST-TESTED (synthetic frame) only; **NOT QEMU-TESTED** |
| xAPIC mode, TCG, SMP | NOT TESTED (the IRQ cases print SKIP in xAPIC mode) |
| `ax_thread_exit` panic when a thread dies still linked | NOT TESTED (it aborts; never triggered on purpose) |

**ARGUED, not tested:** the lost-wakeup window in `ax_waitq_wait_cond` is closed because the condition check, the
enqueue and the block happen in one IRQ-off region on one CPU; no test exercises the window itself. Likewise the rule
"unlink the waiter BEFORE the wake" in `ax_waitq_interrupt` cannot be observed on one CPU (both orders sit inside the
same IRQ-off region), so no test can fail on it; it is a design rule that matters once SMP exists.

Timeouts are lower bounds: after expiry the thread is READY behind other threads and may run up to several slices
later.

## Running

- Host: `sh tests/host/preempt/run.sh` (also picked up by `tests/host/run-all.sh`). Writes only under `$AX_TMP`.
- QEMU (needs KVM): `sh tests/qemu/preempt.sh`, negatives `... nohook` and `... noproducer`.
