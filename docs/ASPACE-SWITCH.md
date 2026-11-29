<!-- SPDX-License-Identifier: MIT -->
# Address-space switch in schedule()

Status: DESIGN ONLY (nothing implemented, nothing compiled or run). Feeds T044 (several processes) and T025 (mm).
Owners: L04 (kernel/mm side: per-CPU active space, `ax_aspace_switch_cpu`, TLB shootdown) and L05 (kernel/sched side: `schedule()`, `struct ax_thread`). Author: L05-W08.
Labels: PROBED = read in the code at main 9868dd62 (kernel/sched and sched.h lines are unchanged since f4b8feb6; the paging.h and aspace.c lines were re-cited because L04's per-CPU active space landed; mm_early.c does not exist, the CR4.PGE line is in mm_cpu.c); BELIEVED = reasoning, not run (notably nothing was run on two CPUs).

Dependencies not on main when this was written:
- The GS convention and the per-thread user GS in section 5 depend on W12's `agent/L05-W12-regs1n` (a1be5b54), which must merge first.
- The invariant they rely on is in docs/USER-REGS-DESIGN.md section 14, which exists only on branch `agent/L05-W12-gsdesign` (not on main yet).
- The per-CPU layout (`active_aspace` at 192) and the lock hand-off rules (ax/spinlock.h, docs/SPINLOCK.md) ARE in main now (PROBED at 9868dd62: percpu.h:94,107,110,136-138; spinlock.h:59-75,267); this note's earlier references to branches f434bc0c / 2cfbfb1b are historical.
- `ax_aspace_switch_cpu` and the per-CPU slot already exist in kernel/mm/aspace.c on main (section 9: today the slot is a static `boot_active` unless -DAX_ASPACE_PERCPU, which nothing defines, and schedule() does not call it; that is fine for the first landing, see the landing order in section 9).
- Lock levels and the hand-off rules refer to docs/SPINLOCK.md and docs/SCHED-BLOCK-UNLOCK.md (both pending, L04 spinlock rev 3 and the sched note).

Design only, no code. PROBED = read on main 9868dd62 (file:line); BELIEVED = reasoning, not run. Feeds T044 (several processes) and T025.

## Today (PROBED)
schedule() (sched.c:177-208) switches FS base, RSP0/gs:0 and the FPU for has_user threads (:192-201) and then ax_ctx_switch (:203). It never
touches CR3: the selftests load one PML4 by hand before creating threads (sched_user_selftest.c:196). That is correct for the threads of ONE
process only (and the first-user boot loads CR3 by hand, kernel/exec/first_user.c:56, see section 9). The mm layer already has the pieces: `ax_aspace_switch_cpu(as)` (aspace.c:222-236; `ax_aspace_switch` is a wrapper, :238) returns at once if the CPU's slot already holds `as`, otherwise stores the slot FIRST and then does a bare
`mov cr3` (aspace.c:231-235, CR3_WRITE :57, no PCID, "PCID later" paging.h:67); `ax_aspace_new/clone` share the kernel half (paging.h:49,62) and
`ax_paging_init` pre-populates EVERY kernel PML4 slot (paging.h:44-45), so the kernel half of every PML4 is identical for ever (the invariant
that makes it safe to run kernel code and stacks under any aspace). The active-space slot is `ACTIVE_SLOT()` (aspace.c:39-58): the percpu `active_aspace` only under `-DAX_ASPACE_PERCPU`, otherwise ONE static `boot_active` (BSP only); `git grep AX_ASPACE_PERCPU` at 9868dd62 finds no definition outside aspace.c, so today the kernel image uses the static.
`ax_aspace_destroy` panics if the space is active ON THE CALLING CPU (aspace.c:145-152; paging.h:50-54 states the caller guarantee for the other CPUs). Refcounting of aspaces is the process layer's (paging.h:57-58).

## 1. Field
`struct ax_thread { ... struct ax_aspace *aspace; }` (sched.h next to `task`, :39): the space this thread runs user code in. NULL = kernel
thread. Set by the process layer BEFORE ax_thread_start (use the two-step create, sched.h:67-69), never changed while the thread is
RUNNING/READY, except exec on the thread itself (below). Invariant (process layer owns it): a space pointed to by a thread that can
still be scheduled is never destroyed. struct ax_task (W11) owns the object and the refcount; the thread holds a plain cached pointer so
schedule() does not chase `task` (a load and a compare on the hot path). The idle thread and kernel threads have aspace = NULL.
Per CPU: `struct ax_aspace *active_aspace` = what CR3 currently holds on this CPU (replaces the static current_as). It lives on percpu line 3 at offset 192 (`struct ax_aspace *active_aspace`, percpu.h:110, pinned :136; 200..255 reserved): it is
mm/shootdown data and the shootdown IPI handler reads it.

## 2. Where in schedule(): BEFORE ax_ctx_switch, under the locks, in the same arch hook as fs/gs/rsp0
Order inside schedule(), IRQs off, rq lock (and the block_unlock `lk`) held: pick next -> `arch_switch(prev, next)` -> save FPU of prev ->
current = next -> ax_ctx_switch -> (new stack) finish_switch() [release locks, free zombie] -> restore FPU. arch_switch(prev,next) does, in order:
 (a) save prev's user FS base and user GS value (has_user), (b) load next's FS base, user GS value, RSP0/gs:0, (c) CR3 (see 3).
Why before the stack switch and not in finish_switch: every object touched until the switch (the two thread structs, the rq, the lock words,
the sleeper's waiter on its kernel stack, the per-CPU block) lives in the KERNEL half (heap/static/kstacks/HHDM), which is identical in every
aspace, so a CR3 write there is safe at any point; doing it once, before, covers new threads (which first run ax_sched_thread_begin, never
finish_switch's caller path) with no duplicate code, keeps CR3 load and RSP0/fs/gs one unit (a tick between them is impossible: IRQs off),
and keeps finish_switch free of anything that can fault. Nothing between the CR3 write and the switch may touch user memory (nothing does).
The lock hand-off is unaffected: the lock words are kernel memory, so holding rq/`lk` across the CR3 write and the switch is fine
(BELIEVED; the one rule: NO lock or waiter node may ever live in user memory).
Never use SWAPGS in schedule(): GS_BASE stays = percpu in ring 0 (percpu.h GS contract).

## 3. CR3 rule and cost on the one-process boot path
`if (next->aspace && next->aspace != pc->active_aspace) ax_aspace_switch_cpu(next->aspace)` ; `if (!next->aspace)` (kernel thread / idle) ->
stage 1: switch to ax_aspace_kernel() unless already there ("eager": safe); stage 2: leave the user space loaded ("lazy") only with the
destroy rule below. Cost: ONE load+compare per switch when nothing changes. Boot path with one user thread: user->user (preempt, yield with
no other thread) = no write (same pointer, aspace.c:227-228 returns first); user<->idle = 2 CR3 writes per block/wake cycle in stage 1 (each a
full non-global TLB flush, BELIEVED CR4.PGE is on, mm_cpu.c:116, kernel pages marked AX_MAP_GLOBAL survive); stage 2 lazy removes them.
Selftests that load the PML4 by hand keep working (idle and thread then share that pointer only if registered: they should call
ax_aspace_switch themselves, unchanged).
Destroy rule (why stage 1 is eager): lazy mode leaves a dead process's CR3 loaded on an idle CPU; freeing its tables then is a crash. Stage 2
needs `as->active_cpus` (bitmask or count) set in arch_switch, and destroy waits for/IPIs the CPUs still lazily holding it (same machinery as the TLB
shootdown, which uses a global request: agent/L04-W02-percpu3 dropped the per-CPU tlb_* fields). Until then: destroy only from a context whose CPU has switched to another space, i.e. the reaper/parent, never
inside finish_switch of the exiting thread unless next had a different space loaded (it does in stage 1: eager).

## 4. Fork / exec / exit
fork: child thread gets `aspace = ax_aspace_clone(parent->aspace)` (kernel half shared, paging.h:62) before ax_thread_start. exec: on the calling
thread (preemption disabled, IRQs off): build new space, `t->aspace = new; ax_aspace_switch_cpu(new)` then destroy the old (it is no longer current
on this CPU; other threads of the process must be gone). exit: the last thread of a process drops the task reference; the aspace is destroyed
by the task teardown (wait()/reaper), never while any CPU can have it loaded.

## 5. Interaction with fs_base / user GS (W12 14.3, percpu.h:16-18)
Add `uint64_t gs_base` (user GS value) to struct ax_thread next to fs_base (:48). In ring 0 the user GS lives in MSR KERNEL_GS_BASE (contract), so
arch_switch saves prev's with rdmsr(KERNEL_GS_BASE) and loads next's with wrmsr(KERNEL_GS_BASE), only for has_user threads like fs_base
(sched.c:193-197). New sched_arch_ops entries get_user_gs/set_user_gs (x86: the MSR pair), beside get_fs_base/set_fs_base. Order: saves first,
then loads, then CR3. Two wrmsr + CR3 are the whole per-switch arch cost for a user thread; kernel threads pay none.

## 6. TLB policy
Stage 1: bare CR3 write, no PCID (as aspace.c:235); kernel mappings global. Stage 2 (after SMP + shootdown): PCID: one 12-bit id per aspace per CPU
generation, CR3 = root | pcid (| bit 63 no-flush when this CPU's generation for that id is current); needs INVLPG/INVPCID in the shootdown
handler and a per-CPU "pcid generation" table; do NOT enable before the shootdown IPI exists (stale entries across CPUs). mm changes (ax_map/ax_unmap/protect)
on a space active on several CPUs need a shootdown to `as->active_cpus` (T025).
## 7. Needed from others
W02/mm: DONE in main: `ax_aspace_switch_cpu`, per-CPU slot (behind -DAX_ASPACE_PERCPU); still open: `active_cpus` (optional); the percpu-backed slot is L04's later step (landing order in section 9); L04: percpu `active_aspace` DONE (percpu.h:110); W11: owner of aspace
refcount, sets thread->aspace before start; W12: get/set user GS in sched_arch_ops.

## 8. EXACT stage-1 API between sched and mm (answer to L04, BELIEVED = design; nothing compiled)
Stage 1 is CONFIRMED: EAGER (a kernel thread / idle switches to the kernel space), BARE CR3 write, NO PCID, no bit-63 no-flush.
```
/* kernel/mm (L04), ALREADY IN MAIN (aspace.c:222, paging.h:72) as written here; the old ax_aspace_switch/ax_aspace_current stay as wrappers on it. */
void              ax_aspace_switch_cpu(struct ax_aspace *as);  /* as == NULL means ax_aspace_kernel() */
struct ax_aspace *ax_aspace_active(void);                      /* this CPU's active space, never NULL after init */
/* sched side (sched.h, struct ax_sched_arch_ops gets one optional op, NULL in host tests that do not model CR3): */
void (*set_aspace)(struct ax_aspace *as);                      /* x86: = ax_aspace_switch_cpu: stores active_aspace BEFORE the CR3 write (8a) */
```
Fields: `struct ax_aspace *aspace;` appended at the END of struct ax_thread (rsp stays first; nobody's offsets move), NULL = kernel thread/idle;
`struct ax_aspace *active_aspace;` in struct ax_percpu line 3 at offset 192 (forward-declared type), written ONLY by ax_aspace_switch_cpu on its own CPU,
read by other CPUs (TLB shootdown) with an atomic relaxed load. Nobody else writes either field except: thread->aspace by the process layer before
ax_thread_start and by exec on the current thread (section 4).
WHO CALLS: only arch_switch(prev,next) in schedule() (section 2) and the exec path on the current CPU. Rule in schedule(): `if (prev->aspace || next->aspace) ops->set_aspace(next->aspace);`
KNOWN CONSEQUENCE of that skip rule (BELIEVED, found by W15): a switch from a user thread to a kernel thread is NOT skipped (prev->aspace is set, so set_aspace(NULL) loads the kernel space: eager stage 1), but two kernel threads in a row never call it; so a kernel thread that was started while a user space was loaded keeps running under that stale user CR3 with `active_aspace` still equal to that space. This is harmless: the kernel half is identical in every PML4, so kernel code and stacks are valid, and the only effect is a spurious shootdown IPI for that space. It cannot happen after the first user-to-kernel switch because of the eager rule.
(so pure kernel-thread to kernel-thread switches and every existing selftest that loads CR3 by hand and creates threads with aspace == NULL make NO call and are unchanged).
CONTEXT at the call: IF=0 (schedule() is IRQ-off), the rq lock held, plus the one block_unlock hand-off lock (waitq lock) when coming from block;
preemption irrelevant; a tick cannot run. The callee is therefore in a lock-held, IRQ-off region.
BEHAVIOUR: `if (!as) as = ax_aspace_kernel(); if (as == pc->active_aspace) return;` otherwise FIRST `pc->active_aspace = as` (atomic relaxed store + compiler barrier),
THEN one `mov cr3, as->root_phys` (memory clobber). The order is store-then-CR3 (corrected by L04's shootdown design, see 8a: the opposite order can lose a flush).
It reads nothing from `as` except root_phys.
MUST NOT: allocate; printk/log; spin on or take ANY lock (not even a level-2 mm lock: we hold 1a/1b and the callee must stay lock-free, otherwise the order rule breaks); sleep/yield/call
schedule(); touch user memory; panic on `as` being the already active space (that is the fast return). `as` must be alive: guaranteed by the invariant "a space pointed to by a thread that can still be
scheduled is never destroyed" (a debug build may assert `as->root_phys != 0`).
DESTROY RULE (stage 1): ax_aspace_destroy(as) panics iff `as == ax_aspace_active()` of THIS CPU (today's behaviour, aspace.c:151-152). Safety on SMP comes from the order of the process layer, not from
the callee: the aspace reference held by a thread is dropped in finish_switch() of that thread's zombie hand-off, i.e. AFTER its CPU executed set_aspace for the next context. Because every CPU is eager (never
idles on a user space), when the last reference is gone no CPU has the space in `active_aspace`. Later (lazy stage): `as->active_cpus` mask maintained by ax_aspace_switch_cpu (atomic or/clear) and
destroy waits/IPIs the set. Stage 1 may IPI ALL online CPUs for a shootdown (ax_tlb_shootdown(as, va, pages) iterating online CPUs and filtering by `active_aspace == as` in the handler).
HOST TESTS: sched host tests leave `set_aspace` NULL (guard `if (ops && ops->set_aspace)`); a new test model records the calls and asserts: no call for kernel-to-kernel, one call with NULL when a user thread
is followed by idle, one call with the new space when processes alternate, none when the same space repeats.

### 8a. Why `active_aspace` is stored BEFORE the CR3 write (CORRECTION from L04, checked by L05-W08; BELIEVED: x86 memory-model reasoning, not run on two CPUs)
Protocol. Receiver R (switching to space B): `store active_aspace = B; compiler barrier; mov cr3`. Sender S (changes a PTE of B): `write PTE; mfence; load active_aspace of every CPU; IPI (INVLPG/flush) the CPUs where it equals B`.
This is a Dekker pattern: R's store of `active` then its TLB fills (page walks after the CR3 load; MOV CR3 is serializing, so it also drains R's store buffer: BELIEVED from the SDM, not re-read here), against S's PTE store then its load of `active` (the mfence orders them).
WRONG order (what the first version of this note said: CR3 first, then store). R: `mov cr3 (B)` at t1; the hardware walks and caches the OLD PTE at t1.5; S: writes the PTE at t2 > t1.5, mfence, reads `active` at t3 < R's store at t4: sees the old value, sends NO IPI; R stores `active = B` and keeps a stale translation: a LOST flush. (Confirmed by me with this interleaving.)
RIGHT order (store, then CR3). Interleavings of S's load of `active` against R's store:
 (i) S's load comes BEFORE R's store in the coherence order of `active` (S saw the old value, sent no IPI). Then S's PTE write was globally visible before S's load (mfence), hence before R's store, hence before R's `mov cr3` completes, so every page walk R does after the CR3 load reads the NEW PTE: nothing stale can be cached. Correct without an IPI.
 (ii) S's load comes AFTER R's store: S sees B and sends the IPI. The IPI is held until R re-enables interrupts (schedule() runs with IF=0), so it arrives after the CR3 load and its handler (which re-checks `active == B`) flushes: correct. If S's PTE write was ALSO visible before R's CR3 load, the flush is merely redundant: the cost of this order is a possible SPURIOUS IPI to a CPU that is about to load the space, never a missed one.
 (iii) R's CR3 load comes after S's PTE write in real time: R's walks see the new PTE whatever S read (covered by (i)/(ii): either no IPI is needed, or an IPI arrives and flushes harmlessly).
Opposite direction (R leaves space A for B): after `store active = B` and before `mov cr3`, R still holds A's non-global entries while S, reading `active == B`, sends no IPI for a change to A. Safe because `mov cr3` then flushes them, and in that window R runs only kernel-half code (no user memory access in schedule(): section 2). This argument holds for stage 1 (no PCID); with PCID a CR3 write does NOT flush the old space's entries, so the PCID stage must re-derive it (section 6).
Kernel-half (global) mappings are a different problem (no per-space `active` test): not covered here.

## 9. The first-user boot (T043, new in 9868dd62) and the planned hook (PROBED = read at 9868dd62; the fit is BELIEVED, nothing built)
`ax_first_user_boot(elf, len)` (kernel/exec/first_user.c:32, only with -DAX_FIRST_USER_BOOT, default OFF; header first_user.h:31) does, in order: `ax_aspace_new` (:39), `ax_exec_load_aspace` into it (:41), range checks (:44), `ax_thread_create_suspended("init", init_thread)` (:50), `ax_thread_set_user(t, 0)` (:54), then
`ax_aspace_switch(as)` by hand (:56, comment: "the scheduler does not switch CR3: one aspace"), `ax_thread_start(t)` (:57), `ax_sti()`, and the boot context loops `ax_sched_yield()` as the idle thread (:59). `init_thread` (:19-24) calls `ax_enter_user(entry, sp)` (usermode.c:175), which writes GS_BASE/KERNEL_GS_BASE itself (first_user.c:20-22).
Facts that matter here: (a) it sets NO `t->aspace` (the field does not exist yet); the hand CR3 load is the only thing putting init's space under init; (b) the load happens on the BOOT context (= the idle thread), before init exists in the run queue; the idle thread then keeps running (and yielding) under init's PML4; (c) failure paths all precede the CR3 load ("CR3 is unchanged on failure", first_user.h), (d) the space is leaked on purpose, init never exits.
HOW IT FITS the planned `set_aspace` hook (section 8): the hook REPLACES the hand load. Change to first_user.c when the sched hook lands (one commit with it, owner L05-W13 for first_user.c; L05-W08 sched side): after `ax_thread_set_user(t, 0)` set `t->aspace = as` (a setter `ax_thread_set_aspace(t, as)` next to ax_thread_set_user, because the two-step create is the documented place, sched.h:67-70) and DELETE the `ax_aspace_switch(as)` line. The first `schedule()` from the boot/idle context to init then runs `set_aspace(as)` (the CR3 write) with IF=0 under the rq lock, exactly the rule in 8 (`prev->aspace || next->aspace` is true because next->aspace != NULL). The idle thread has aspace NULL, so when init blocks or the idle yields back, the hook loads the kernel space: the idle no longer runs under init's PML4 (stage 1 eager, section 3). `ax_first_user_boot` itself keeps its shape (returns only on failure, parks as idle).
What must NOT happen: leaving the hand `ax_aspace_switch(as)` in AND the hook is harmless (same pointer, early return) only while `AX_ASPACE_PERCPU` is off or the slot is correct on that CPU; but it is dead code and hides a missing `t->aspace` (init would silently run on the kernel space after the first idle round trip). So delete it, and add a host/QEMU check that `t->aspace == as` before ax_thread_start. Ordering note for the user GS: schedule() will call `set_user_gs(next)` (section 5) for init's first run with the value saved at creation (0 from ax_thread_set_user, BELIEVED) and `ax_enter_user` then overwrites GS_BASE/KERNEL_GS_BASE on the init stack: compatible, the last write wins and it is the correct one; do NOT add a swapgs in the init path.
LANDING ORDER (L04-DESIGN, stated by L04, BELIEVED here; supersedes the earlier wording that the flag must flip with the hook): UP first. The sched hook (`ax_thread.aspace`, the optional `set_aspace` op calling `ax_aspace_switch_cpu`, and the first_user change above) lands with NO flag: on one CPU the static `boot_active` slot in aspace.c is exactly right and `ax_aspace_switch_cpu` already stores it BEFORE the CR3 write. Later, on L04's branch agent/L04-W08-aspace-percpu: a one-time `ax_aspace_percpu_adopt()` right after the BSP percpu block is installed (before any AP starts) copies the BSP's current space into `percpu->active_aspace`, and the percpu-backed slot is used; that matters only with SMP (SMP + AX_SCHED_BOOT is #error-guarded until the usermode.c conversion). Constraint on mm: `ax_aspace_switch_cpu` stays callable with IF=0 with the rq and hand-off locks held, and the old `ax_aspace_switch`/`ax_aspace_current` wrappers stay.
Tests that already exist at this base and must keep passing: tests/host/first-user (run.sh uses a fake yield and host aspace; it will need the fake CR3 model to see the schedule()-side write or to accept `t->aspace`), tests/qemu/first-user (QEMU; not run by me).
NOT IMPLEMENTED ANYWHERE YET (PROBED at 0e3085ad: no sender code in the tree): the sender side of the 8a protocol (PTE write, mfence, scan of the online CPUs' `active_aspace`, IPI) and the shootdown IPI handler. Only the receiver half (store the slot, then CR3) exists, in `ax_aspace_switch_cpu`. Until the sender side exists nothing orders against it, so today the receiver order is harmless and unproven by any test; it must be wired and tested together with the shootdown (T025).
