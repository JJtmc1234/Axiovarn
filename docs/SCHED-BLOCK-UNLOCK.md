<!-- SPDX-License-Identifier: MIT -->
# ax_sched_block_unlock, switch hand-off, zombie hand-off

Status: DESIGN ONLY (nothing implemented, nothing compiled or run). Owner: L05 (kernel/sched); lock API owner: L04 (ax/spinlock.h). Author: L05-W08.
Labels: PROBED = read in the code at main 9868dd62 (file:line; kernel/sched, sched.h, waitq and preempt are byte-identical between f4b8feb6 and 9868dd62, so every sched.c/preempt.c cite below is unchanged); BELIEVED = reasoning, never run on two CPUs.
Related (these two were branches when this was written and ARE IN MAIN at 9868dd62: ax/spinlock.h hand-off rules at spinlock.h:59-75, levels 1a/1b :95-98, `ax_spin_handoff_release` :267; ax/percpu.h with typed `pending_unlock` :94, `rq_lock` union :107, `active_aspace` :110, pinned :134-138, checked by tests/host/percpu-layout): agent/L04-W04-spin rev 3 2cfbfb1b (ax/spinlock.h: hand-off rules, rule 4 exception, levels 1a waitq / 1b rq) and
agent/L04-W02-percpu3 f434bc0c (ax/percpu.h final layout: typed `pending_unlock`, `rq_lock` union, `active_aspace`). Also W09's finding A (agent/L05-W09-smp-repro), the REJECTED
wake_intr token (tests sched.wake-intr-ready-noop / wake-intr-running-noop pin "no token", tests/host/sched/test_sched.c:176) and docs/ASPACE-SWITCH.md, which uses the same hand-off.

## 1. The primitive
```
#define AX_BLOCK_INTR 1u
/* Caller holds `lk` (e.g. the waitq lock) with IRQs off (flags irqf from its ax_spin_lock_irqsave), thread already linked on the
 * wait structure. Returns 0 (woken / token / spurious) or -AX_ERESTARTSYS (INTR && sig_pending, or wake_intr). On return `lk`
 * is NOT held and IRQs are restored to irqf. Never returns holding lk. */
int ax_sched_block_unlock(struct ax_spinlock *lk, uint64_t irqf, unsigned flags);
```
Steps (all on this CPU; the rq lock is taken AFTER lk: order waitq > rq, matches waitq.c:3-4 "waitq -> sched only"):
1. take the rq lock; 2. `if (wake_pending)`: consume, release rq lock and lk, restore irqf, return 0 (this is today's sched.c:232 / :262-263);
3. `if (flags & INTR && sig_pending)`: release both, restore, return -AX_ERESTARTSYS (sched.c:260-261); 4. state = BLOCKED, intr_ok = !!(flags & INTR);
5. `pc->pending_unlock = lk` (typed `struct ax_spinlock *`); `schedule()` WITHOUT releasing lk or the rq lock (`pc->rq_lock.lock`); 6. when this thread resumes (see 3), `intr_ok = 0`,
`restore(irqf)`, return `intr_hit ? -AX_ERESTARTSYS : 0` (sched.c:270-278 unchanged).
Why it closes finding A (BELIEVED): the waker (waiter_finish, waitq.c:54-61) runs UNDER the waitq lock `lk` and calls ax_sched_wake(_intr)
inside it. The sleeper holds `lk` from the `w.result == 1` check to after the switch, so the waker cannot run in that window; when it
runs, the target is already BLOCKED (wake pushes it) or has not yet reached the check (then the check sees w.result != 1 and never sleeps).
No token is needed for waitq waiters. wake_pending stays for raw users (sched.c:249) and for a wake from an ISR/any other lock.
NO-SWITCH RETURNS (spinlock.h rev 3 NO-SWITCH RETURNS): schedule() has early returns that do NOT switch: sched.c:183 (nothing else to run, prev still runnable) and :186
(`next == prev`, e.g. the idle thread calling block/yield). With the rq lock taken at schedule() entry, each such return must release it ITSELF, and in block_unlock also `lk`,
in the same order as the hand-off (rq first, then lk) with `ax_spin_handoff_release`, clear `pending_unlock`, and only then `ax_spin_irq_restore(irqf)` in the caller; otherwise the
lock leaks. Both paths (switch and no-switch) therefore end in ONE helper, release_handoff(pc) (section 3), called from finish_switch() on the new stack or directly on the no-switch path.

## 2. Switch race: "pushed before rsp saved" (BELIEVED hazard, PROBED lines)
Today yield pushes `me` on the queue (sched.c:223) and the real rsp is stored later by ax_ctx_switch (switch.c:21, called at sched.c:203);
wake pushes a BLOCKED thread whose rsp may not be saved yet. On SMP another CPU can pop it in between and load a stale rsp.
Fix (stage 1, one shared run queue): schedule() takes the rq lock, pops, switches, and the lock is released by the NEXT context right
after ax_ctx_switch returns on the new stack (finish_switch below). Every rq_push/rq_pop takes that lock, so nobody can pop prev until
its rsp is stored. Same hand-off carries `lk` from block_unlock (a CPU releases at most two: rq lock then lk: release in the reverse
order of acquisition: rq first, then lk).
Stage 2 (per-CPU run queues, migration): additionally `t->on_cpu` (u32 in struct ax_thread, acquire/release): schedule() sets
next->on_cpu = 1 before switching and, after popping, spins `while (load_acquire(&next->on_cpu)) relax` (it is another CPU still
finishing its switch away from it); finish_switch stores `prev->on_cpu = 0` with release AFTER ax_ctx_switch stored prev's rsp. With one
shared queue and the rq lock held across the switch, on_cpu is redundant (it is still maintained: cheap, and it gives debug asserts).

## 3. finish_switch() (new static in sched.c; runs on the NEW stack right after ax_ctx_switch, and at the top of ax_sched_thread_begin)
```
static void release_handoff(struct ax_percpu *pc) {   /* IRQs are off; also called directly on the no-switch returns */
    struct ax_spinlock *lk = pc->pending_unlock;       /* the one non-rq lock still held across the switch, or NULL */
    pc->pending_unlock = NULL;
    ax_spin_handoff_release(&pc->rq_lock.lock);        /* rq (1b) FIRST: plain unlock, IF stays 0 */
    if (lk) ax_spin_handoff_release(lk);               /* then the waitq lock (1a); NOT unlock_irqrestore: the flags belong to the sleeper's stack */
}
static void finish_switch(void) {                      /* runs on the NEW stack */
    struct ax_percpu *pc = this_cpu();
    struct ax_thread *prev = pc->switch_prev;          /* set by schedule() before the switch */
    pc->switch_prev = NULL;
    release_handoff(pc);
    prev->on_cpu = 0 (release);
    if (prev->state == ZOMBIE && !prev->static_mem) free(prev->kstack, prev);   /* zombie hand-off, 4 */
}
```
It replaces ax_sched_reap() at sched.c:204-206 and 214. `ax_sched_thread_begin` (sched.c:210-217) calls finish_switch() first and only
then `restore(0x200)`: unlock BEFORE sti, never the reverse. The sleeper, when it resumes, restores ITS OWN irqf (spin helper
ax_spin_irq_restore); it must not call unlock_irqrestore (double unlock). L04's spinlock rev 3 (agent/L04-W04-spin 2cfbfb1b, in main since 9868dd62) documents exactly this: unlock from the other stack is legal
(`ax_spin_handoff_release`), dbg_owner tolerates it, rule 4 excepts the rq lock and the one waitq lock handed over, one non-rq lock only, no-switch returns release themselves.

## 4. Zombie hand-off
Today ax_thread_exit queues itself on the global `zombies` list (sched.c:320) while still on its own kstack, and any later thread's
ax_sched_reap frees it (:162-173): on SMP another CPU can free the stack under the exiting CPU (use-after-free). New rule: exit sets
state = ZOMBIE and switches away with `switch_prev = me`; finish_switch() on the NEXT context of the SAME CPU frees it after its rsp is
saved and nothing can reach it (it was never on a queue; waiter == NULL is checked by the existing panic, :310). The global `zombies` list
and `ax_sched_reap()` disappear; ax_sched_reap stays as an exported no-op wrapper until the tests stop calling it (sched_selftest.c).
Static threads (static_mem) are never freed (sched.c:170). The idle thread is never ZOMBIE: exit of an idle becomes a panic
(today it would put &idle_thread on zombies and the next reap would ax_free a static, T043 note).

## 5. One-CPU degenerate form (what changes: nothing observable)
lk = no-op lock and AX_ARCH_ENABLE_SMP=0 (spinlock.h:141-147, 183-186: compiler barrier only); the rq lock too. block_unlock = today's
block/block_intr with one extra argument (irqf, which wait_core already holds as `f`, waitq.c:80). The old ax_sched_block and
ax_sched_block_intr stay as thin wrappers (`ax_sched_block_unlock(NULL, ax_sched_irq_save(), 0/AX_BLOCK_INTR)`), so tests/host/sched, sched_selftest.c
and the selftest negative controls (the test-only sched defines) keep working. switch_prev/pending_unlock are written and read on the same CPU in the
same schedule() call: no observable behaviour change. finish_switch's free of a zombie moves from "next reap" to "right after the
switch": observable only as the free happening slightly earlier (still after the zombie is off its stack). Land order: (1) wrappers +
finish_switch + switch_prev with SMP=0, run every sched test; (2) rq lock/zombie via the per-CPU fields with the SMP=0 locks;
(3) AX_ARCH_ENABLE_SMP=1 with the two-CPU host model (W09's repro must then flip from failing to passing).

## 6. Final per-CPU field list: struct ax_percpu in kernel/include/ax/percpu.h (in main at 9868dd62; PROBED there, and pinned by tests/host/percpu-layout). Offsets in bytes
| line | field (offset) | type | note |
|---|---|---|---|
| 0 | current (16) | struct ax_thread * | gs:16, pinned; replaces `static current` (sched.c:15) |
| 0 | preempt_count (32) / need_resched (36) | int32_t / uint8_t | replace preempt.c `preempt_off` and `resched_pending` (preempt.c:10-11) |
| 1 | idle (64) | struct ax_thread * | this CPU's idle thread (BSP: &idle_thread; APs: embedded or allocated, has a 576 B FPU area) |
| 1 | slice_left (72), last_switches (80), total_switches (88) | uint64_t | widened from preempt.c:8-9 and sched.c:21 |
| 1 | pending_unlock (96) | struct ax_spinlock * | lock handed to the next context to release (block_unlock); typed, no cast |
| 1 | saved_irq_flags (104) | uint64_t | RESERVED / UNUSED: NOT for hand-off flags (a thread's irq flags stay on its own stack) |
| 1 | switch_prev (112) | struct ax_thread * | thread we just switched away from (finish_switch, zombie hand-off) |
| 1 | idle_sleeping (120) | uint8_t | set while in sti;hlt in the idle loop (sched.c:330); wakers send a resched IPI iff set; sched_reserved 121..127 free (a u8 resched_ipi_sent may go at 121) |
| 2 | rq_head (128), rq_tail (136) | struct ax_thread * | run queue, typed |
| 2 | rq_ready_n (144) | uint64_t | size_t today (sched.c:19) |
| 2 | rq_lock (152) | `union { uint64_t raw[2]; struct ax_spinlock lock; }` | 16 B; use `pc->rq_lock.lock`, no cast; percpu.h holds the sizeof assert; rq_reserved 168..191 |
| 3 | active_aspace (192) | struct ax_aspace * | docs/ASPACE-SWITCH.md; 200..255 reserved |
Per THREAD (struct ax_thread, not per-CPU): `uint32_t on_cpu` (stage 2), `uint8_t is_idle` (replaces every `t != &idle_thread` test:
sched.c:184,187,223-224,246,287; preempt.c:98), `int cpu` last CPU (stage 2), `struct ax_aspace *aspace` (docs/ASPACE-SWITCH.md). Globals that stay global but locked: `next_id` (atomic add,
sched.c:20), waitq `timed_head` + its lock, wait_bind slots (one lock each), `arch_ops` and the user_return hook (boot-time set,
release-store before APs start). Stage 1 uses ONE shared run queue = the BSP block's rq_* (`ax_percpu_of(0)`), taken by every CPU
under its rq_lock; stage 2 gives every CPU its own and adds the wake-time CPU choice + IPI.

## 7. Note for the first-user boot (T043, new in 9868dd62; PROBED at 9868dd62, the consequence is BELIEVED)
`ax_first_user_boot` (kernel/exec/first_user.c:32, only with -DAX_FIRST_USER_BOOT) creates the init thread suspended, starts it, then parks the boot context as the idle thread in `for (;;) ax_sched_yield()` (:59) after `ax_sti()`. Nothing in it blocks or takes a waitq lock, so it does not use `ax_sched_block_unlock` and needs no change for it. Two points for the implementation: (1) its idle loop relies on the no-switch return of schedule() (sched.c:183: nothing else to run, prev still runnable, returns) and on `next == prev` (:186): both release the rq lock themselves under the new scheme, exactly as sections 1 and 2 say; the QEMU test tests/qemu/first-user exercises that path, so keep it passing. (2) The init thread's first run starts at `ax_sched_thread_begin` (see section 3), which calls finish_switch() before `init_thread` runs `ax_enter_user` (a noreturn that starts with cli, usermode.c:175): the rq lock handed over by the switch is therefore released before ring 3 is entered. The address-space side (the hand CR3 load at first_user.c:56 becomes `t->aspace = as`) is in docs/ASPACE-SWITCH.md section 9.
Landing order for the address-space side (L04-DESIGN, BELIEVED here): UP first, the sched hook calls `ax_aspace_switch_cpu` with NO build flag (the static slot is right on one CPU); L04's later `ax_aspace_percpu_adopt()` (branch agent/L04-W08-aspace-percpu) moves the slot into percpu for SMP. `ax_aspace_switch_cpu` is called with IF=0 and the rq lock (and the waitq hand-off lock) held, so it stays lock-free; details in docs/ASPACE-SWITCH.md section 9.
