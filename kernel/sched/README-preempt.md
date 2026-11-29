<!-- SPDX-License-Identifier: MIT -->
# Preemption, wait queues, sleep, interruptible waits (L05-W09)

Files: `wait_bind.c` (L07 axfs/wait.h binder, see below), `preempt.c` (tick hook, slices, preempt disable/enable, user-return hook), `waitq.c` (wait queues, timed and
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
| axfs binder `wait_bind.c` (tty-style read: data, VTIME timeout, signal -> `-AX_EINTR`, lost-wakeup window, hash collision, wake_all), 28 checks (`test_wait_bind.c`, real scheduler) | HOST-TESTED; mutations of wait_bind.c fail by CHECK |
| Binder on QEMU: `ax_wait_until` woken by `ax_wake` from a self-IPI, `-AX_EINTR` from an ISR, `ax_wait_until_ms` vs `ax_tty_now_ms` | QEMU-TESTED **only on a scratch tree with L07's header added** (37 pass, `noproducer` rc 35); on this branch alone it prints SKIP: L07's `axfs/wait.h` is not in main |
| Ring-0 tick with a pending signal does not call the user-return hook | QEMU-TESTED |
| User-return hook called ONCE for a real ring-3 frame of a user thread with `sig_pending` set (not called with it clear), in-place frame edit, same frame pointer, handler redirect and resume with all user registers intact (`tests/qemu/preempt-user.sh`) | QEMU-TESTED (KVM, x2APIC; **in-place edit contract only**, limits below); negatives `nohook`, `corrupt`, `nogate` each rc 35 |
| A ring-3 WRITE to the user-read-only page (W12's `ax_testlib_add_ro_page`) takes a #PF: CR2, error code P\|W\|U, user cs/ss, rip = the store, page unchanged, program resumed (`preempt-user.sh`) | QEMU-TESTED (KVM, x2APIC); negative `writeok` (store aimed at a writable page) rc 35 by `ro-write-faults`. Only the read-only bit of one test page is shown, not a general user-fault path |
| User-return hook runs AFTER the yield when the tick yields from a ring-3 frame; hook returning a DIFFERENT frame | HOST-TESTED (synthetic frame) only; **NOT QEMU-TESTED** |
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
- QEMU, ring-3 user-return hook (needs KVM `-cpu host`, x2APIC): `sh tests/qemu/preempt-user.sh`, negatives `nohook`, `corrupt`, `writeok`, `nogate` (all rc 35; `nogate` edits `preempt.c` in the build, refuses a dirty tree, restores by trap).
  The phases are driven by a ring-3 tick counter, so a normal run has exactly 30 ring-3 ticks on any host speed.
- `tests/host/run-all.sh` is host only: no QEMU test (neither of the two runners above) is part of it.

**Limits of the ring-3 hook test (`preempt-user.sh`), verbatim from its header:** the hook edits the frame IN PLACE and returns the SAME frame pointer; returning a different frame is NOT tested. Nothing there checks swapgs/GS (W12's `usermode_inttest` does). The idle thread is the boot context; a yield from this ring-3 frame (hook-after-yield ordering) is NOT tested. The hook does no user-memory copy (the phase-1 rule above, non-sleeping copy and SIGSEGV on failure, is NOT tested). The user "handler" is a stub that reports rdx and jumps back: there is no real signal layer (no sigframe, no sigreturn). NOT x2APIC-independent.

## axfs/wait.h binder (`wait_bind.c`)

`ax_wait_until(chan, cond, arg)` -> 0 or `-AX_EINTR`; `ax_wait_until_ms(chan, cond, arg, ms)` -> 1 cond true / 0 timeout /
`-AX_EINTR`; `ax_wake(chan)` = wake_all; `ax_tty_now_ms()` = `ax_now_ms()`. A channel is an opaque pointer hashed onto one of 64
wait queues; sharing a slot only causes spurious wakes, which the wait absorbs because it re-tests its own cond. All waits are
interruptible and `-AX_ERESTARTSYS` is mapped to `-AX_EINTR` inside the file. The queue-based function that used to be called
`ax_wait_until_ms` is now `ax_waitq_wait_cond_ms` (the name belongs to the axfs header). `Makefile.inc` builds `wait_bind.c`
only when `kernel/fs/include/axfs/wait.h` exists; until L07's header is in the tree it is excluded from the kernel image.
The lost-wakeup window inside the binder is closed by the same IRQ-off argument as above (ARGUED); the host test shows that the
old check-then-sleep pattern loses a wakeup in the same schedule and that the binder does not.

## Known limits of the wait queues and of the host script (documented, harmless, no code change planned)

- **FIFO is per wait, not per slot.** A waiter that wakes and finds its cond false again (a spurious wake, for example because
  another channel shares its hash slot) re-enqueues at the TAIL, so it loses its place in line. Order among waiters of one
  channel is therefore not guaranteed under contention.
- **`ax_wake` / `wake_all` is a thundering herd on a hot channel.** Every sleeper of the slot is made READY and re-tests its own
  cond; the losers sleep again. Fine for the current users (pipes, tty, locks); a very hot channel would want a dedicated queue
  or `wake_one` with exclusive waiters.
- **`tests/host/sched/run-preempt.sh` stops at the first failing suite** (stubbed scheduler, then real scheduler, then binder): a
  failure in `preempt` hides `waitq_real` and `wait_bind`. When debugging, run the later binaries on their own.
- **ms -> ticks is rounded UP** (`ceil(ms*hz/1000)`), deadline = now + ticks + 1. 55 ms at 100 Hz is 6 ticks and expires at N+7;
  1 ms is 1 tick, never a non-blocking poll. Tested with non-multiples of the tick (a multiple like 50 ms cannot tell round-up
  from round-down).
