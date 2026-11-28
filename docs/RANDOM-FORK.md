<!-- SPDX-License-Identifier: MIT -->
# Random state across fork, vfork, clone and exec (T020 follow-up)

Author: L16-W09, for L05. Based on main 59dddc80 (Integration 17). Companion test plan: docs/RANDOM-FORK-TESTS.md (L16-W10, separate file, linked by name only).
Status: DESIGN NOTE. Nothing here was run in QEMU. Where I read code, I name the file; where code is not on main, I name the branch.

## What I read
- main: `kernel/include/ax/random.h`, `kernel/core/random.c`, `docs/RANDOM.md`, `docs/SYSCALL-ABI.md`, `kernel/arch/x86_64/usermode_stack.c`, `kernel/syscall/handlers.c` (getrandom flags), `docs/SYSCALL-KERNEL.md`.
- NOT on main, read from branches: `agent/L05-W13-main1` (`kernel/exec/exec_glue.c`, `exec.c`) and `agent/L05-W11-main1` (`kernel/proc/`, fork/clone).
- musl 1.2.6 source from `~/.cache/axiovarn/L05-W04/musl-1.2.6` (`src/env/__stack_chk_fail.c`, `src/malloc/mallocng/glue.h`, `src/prng/random.c`, `src/misc/getentropy.c`).

## Decided (facts from the code, or decisions already made)
1. **One global kernel pool.** `random.c` has a single static `rng` (key, pool, counter, state). There is no per-process or per-thread RNG state, and fork/clone/exec do not touch it. `AX_RNG_RANDOM` is ignored (one pool).
2. **The kernel needs no fork hook for the pool.** A forked child is a new task that shares nothing with the pool; it calls the same global generator. Every `get_bytes_seeded` call uses a fresh nonce (`rng.calls` increments) and then replaces the key (fast key erasure), so the output of two calls never repeats, whichever process makes them. Parent and child calling `getrandom` get different bytes as a property of the generator, not of fork.
3. **Locking is the caller's job** (random.h): `RNG_LOCK` is a no-op by default. This is the one fork-relevant kernel requirement: once two tasks can run `getrandom` at the same time (preemption is on main, SMP is not), the boot code must define `RNG_LOCK`/`RNG_UNLOCK` as irqsave/irqrestore, or two tasks could read the same `rng.calls` nonce and the same key and get **identical bytes**. This is a real hazard for the "fork then both call getrandom" case, not a theoretical one. See kernel change K1.
4. **Seed state is per boot, not per VM image** (RANDOM.md): a snapshot restored in QEMU resumes with the same pool. That is the VM-clone problem, a different problem from fork, and it is NOT solved.
5. **AT_RANDOM** is 16 bytes copied by `ax_user_stack_build(..., random16, ...)` (`usermode_stack.c`) onto the new stack and announced with `AX_AT_RANDOM`. The caller supplies the bytes; the builder neither generates nor checks them.

## What each operation duplicates

| Operation | Kernel pool | User address space | Userspace RNG-ish state | Needs from the kernel |
|---|---|---|---|---|
| `fork` (clone with no flags) | not touched | copy (COW or eager) of everything | **all of it is duplicated byte for byte**: stack canary, mallocng secret, any libc/app PRNG state, AT_RANDOM bytes still on the stack | nothing for the pool; see K1 for locking |
| `vfork` (CLONE_VM with CLONE_VFORK) | not touched | **shared**, parent suspended until child execs or exits | one copy, shared; child must not modify it (no returning from the vfork caller, no `getrandom`-derived writes into libc state) | nothing; if `vfork` is not implemented say so, do not alias it silently to fork without suspending the parent |
| `clone` with CLONE_VM (no CLONE_THREAD) | not touched | shared | shared, both run concurrently: two processes mutate one PRNG state, which is a data race in userspace, and they share the same canary and secret | nothing for the pool. The first clone version is single-threaded (SYSCALL-ABI.md, tkill note), so which CLONE_* combinations are accepted is L05's decision |
| `clone` with CLONE_THREAD | not touched | shared | shared; each thread gets its own TLS canary slot but musl copies the same value | not on main yet, see Open O3 |
| `execve` | not touched | **replaced** | all old userspace state is gone; the new image starts from the fresh stack the kernel builds | **a fresh AT_RANDOM per exec** (K2) |

`getrandom(2)` itself keeps no per-process state, so it is safe in every row above provided K1 holds.

## What musl 1.2.6 does with it (read from source)
- **Stack canary**: `__init_ssp(aux[AT_RANDOM])` copies the first 8 bytes into `__stack_chk_guard` and `pthread_self()->canary`, then zeroes byte 1 (`__stack_chk_fail.c`). It runs once at startup. **fork copies it, so parent and child (and every later fork child) share one canary.** This is the same on glibc and is accepted practice, but it means the canary cannot protect against a fork-server brute force (an attacker who crashes children learns the canary byte by byte). Mitigation if wanted is a different design (re-exec), not a kernel pool change.
- **mallocng secret**: `get_random_secret()` takes bytes 8..15 of AT_RANDOM (`mallocng/glue.h`). Also set once, also copied by fork. If AT_RANDOM were missing, both the canary and the secret fall back to the address of a local times 1103515245, i.e. address-derived and weak.
- **No arc4random**: musl 1.2.6 does not provide `arc4random` (rg over the tree finds none), so there is no userspace CSPRNG buffer to duplicate or to reseed.
- **`random()`/`rand()`**: BSD-style generator in `src/prng/random.c`, seeded deterministically (default seed 1), state in libc statics, **duplicated by fork**: parent and child produce the same sequence. This is standard POSIX behaviour and not secret material. Programs needing unpredictability must call `getrandom`.
- **`getentropy`** (`src/misc/getentropy.c`) loops on the `getrandom` syscall with flags 0, max 256 bytes per call. With flags 0 it relies on our `-EAGAIN` before seeding: see K3 and O1.

Conclusion for fork: no userspace reseed hook is needed for musl 1.2.6 because it holds no CSPRNG state. Software that does (OpenSSL, language runtimes, a future arc4random) must reseed itself after fork (the `getrandom` call is enough), or use `MADV_WIPEONFORK` (`AX_MADV_WIPEONFORK` 18 exists as a constant in abi_types.h; whether `madvise` implements it is open, O4).

## Kernel changes needed (listed, NOT implemented here)
- **K1: lock hook for the RNG (most important).** Boot code must define `RNG_LOCK/RNG_UNLOCK` (irqsave) before `random.c` is built, and the same definition must be visible to every file that includes `random.h`. Without it, concurrent `ax_rng_getrandom` calls from two tasks can duplicate output. Owner: L16 with L04/L05 (irq API). Test: two tasks hammer `getrandom` and compare outputs (L16-W10's plan).

  **When K1 becomes a bug (read from main, not run):** the core is safe only while one context at a time is inside `rng_*`. The triggers are: (a) **preemption** (the scheduler pieces are built on main; but see the interrupt finding below, the plain syscall path runs with IF=0): `kernel/sched/Makefile.inc` builds `preempt.c` and `waitq.c` as soon as `kernel/arch/x86_64/time.c` exists, and it does on main, so a timer tick can switch tasks. A task preempted inside `get_bytes_seeded` (after it read `rng.key` and `rng.calls`, before it replaced the key) lets a second task read the same key and the same nonce, so **both get identical bytes**, or the second sees a half-updated key. The same race exists between `rng_add_entropy` and `rng_get_bytes` if any interrupt handler credits entropy. (b) **SMP**: no AP startup exists on main today (the MADT is only parsed; gdt.c and irq.c say single CPU, `TODO(SMP)`), so SMP is the later trigger; it then needs a real spinlock, because disabling interrupts does not stop another CPU.

  **Interrupts at syscall entry (checked on main only, by reading, nothing run):** they are OFF. `AX_SFMASK` is `0x47700` (`kernel/include/ax/usermode.h:18`, "clear IF DF TF NT AC IOPL on SYSCALL entry"; I decoded the bits and IF 0x200 is in it), it is written to the SFMASK MSR at `kernel/arch/x86_64/usermode.c:125`, and the entry stub `syscall_entry` (`usermode.c:54-74`) has no `sti`. A search of `kernel/syscall` and `usermode.c` for `sti`, `irq_restore`, `ax_sched_halt` and `ax_waitq_wait` found nothing. So **K1 is not hit by the plain `getrandom` syscall path today**: it runs with IF=0 and a timer tick cannot preempt it. K1 becomes real when any of these is true: (1) blocking `getrandom` (O1) or any other interrupt-enabled wait inside the syscall; (2) any RNG caller running with IF=1 (NOT checked: I did not search other kernel callers of `rng_*`); (3) SMP, where IF=0 on one CPU does not exclude another. The lock should still go in before any of these lands. NOT checked: whether the L05 W11 (`agent/L05-W11-main1`) and W13 (`agent/L05-W13-main1`) branches change the syscall path or enable interrupts.
  **Who defines the lock (proposal, for L16 to relay):** L04 and L06 boot code, through an arch hook, not L16: before `random.c` is compiled, define `RNG_LOCK(fl)`/`RNG_UNLOCK(fl)` in a header that both `random.c` and every includer of `random.h` see (for example `<ax/random_lock.h>`, arch-provided). On the single CPU build, irqsave/irqrestore is enough, and `ax_sched_irq_save`/`ax_sched_irq_restore` in `kernel/include/ax/sched.h` (pushfq; cli / conditional sti) already have the right shape, though they take and return `uint64_t` while random.h's `flags` is an `unsigned long` (same width on x86-64). For SMP the same macros become a spinlock plus irqsave. `tests/host/random/test_lock.c` (W04) only checks that the hook is called and balanced on each path; it does not test concurrency, and no QEMU run exists. L16 keeps `random.c` itself lock-free by design.
- **K2: per-exec AT_RANDOM fill.** `exec_glue.c` on `agent/L05-W13-main1` fills `a.random` with a **file-local stopgap** (RDRAND, else a TSC splitmix mixer, NOT cryptographic), with a TODO to call `ax_rng_getrandom(buf, 16, 0)` and fall back to `AX_RNG_INSECURE` on `-EAGAIN`. Needed: replace the stopgap by that call. Requirements: fresh 16 bytes on **every** exec (including exec after fork, so parent and child images differ); bytes come from the pool only; never reuse the parent's AT_RANDOM; the bytes are not logged. Owner: L05-W13 (code), L16 reviews. Nothing is in main for this: `ax_user_stack_build` has no caller on main.

  **Decided by L05 (relayed by L16):** W13 replaces the stopgap with `ax_rng_getrandom(buf, 16, 0)`. On `-EAGAIN` it retries with `AX_RNG_INSECURE`. Any other error fails the exec with that errno. **Facts on main today (relayed, from L05; I did not re-verify them):** `kernel/syscall/ops_wire.c` is guarded by `__has_include(<ax/proc.h>)` and `proc.h` is not on main (W11's process model is on `agent/L05-W11-main1`, host-tested, not merged), so the fork and clone lines are inert on main and no boot code installs any `ax_syscall_ops`. `.random_fill = ax_rng_getrandom` is not assigned anywhere yet; L05-W10 is wiring it on `agent/L05-W10-random`. Until both land, `getrandom` returns `-ENOSYS` and nothing can fork or exec in ring 3 on main.
- **K3: INSECURE fallback policy for AT_RANDOM.** If the pool is not seeded, exec must still work (a boot without entropy must not fail exec), so it falls back to `AX_RNG_INSECURE` bytes, which are predictable. The kernel should print one warning line per boot when it does this, and the canary is then weak. Under KVM and TCG `-cpu max` the pool is seeded (RANDOM.md); under TCG `-cpu qemu64` it is not.

  **Decided by L05 (relayed by L16):** exactly ONE warning line per boot, text "AT_RANDOM from an unseeded pool", printed the first time exec uses the INSECURE fallback (not once per exec). This matches the proposal above. Test D6 in docs/RANDOM-FORK-TESTS.md should check for exactly one such line.
- **K4 (only if wanted): reseed-on-fork for userspace.** Not needed for the pool. A kernel-assisted mechanism for libraries would be a fork generation counter exposed to userspace (like Linux's vDSO `vgetrandom` generation, or a `MADV_WIPEONFORK` page). Do not build it until a libc needs it.

  **Status (relayed from L05):** the process fork path has no hook for this today and W11 owns it. Nothing is decided beyond "not needed for the pool".

## Open (not decided)
- **O1** (owner: L05, waitqueue from W08/W09; L16 flips the `-EAGAIN` TODO once it exists): blocking `getrandom` before seeding. Today unseeded + no `INSECURE` returns `-EAGAIN` even without `NONBLOCK` (random.h). `getentropy` and callers that do not retry on `EAGAIN` will fail early in boot. Needs the waitqueue (L05-W08/W09).
- **O2** (owner: L05): `vfork` and `CLONE_VM` semantics in L05's process model (W11 branch, not on main). I did not verify which combinations W11 accepts; I only read that `proc_fork == proc_clone(parent, 0)`.
- **O3** (owner: L05): threads (CLONE_THREAD): per-thread canary values. musl copies the process canary into every thread's TLS; same value everywhere.
- **O4** (owner: L05): does `madvise(MADV_WIPEONFORK)` get implemented, or is it `-EINVAL` as an unknown value?
- **O5** (owner: L16, pool reseed after restore; needs a hypervisor generation signal): VM snapshot clones reuse the pool (RANDOM.md). A fix needs a hypervisor notification (for example a VM generation id device) and is out of scope here.
- **O6** (owner: L05 for libc/loader policy, L16 informed): the canary is shared across fork children. Accepted for now; revisit if a fork-server threat model matters.

## Checks to run once forks work (specification only; none run)
1. Parent and child each call `getrandom(buf, 32, 0)` after fork: buffers differ (and neither is all zero). Repeat many times; it should never be equal.
2. Two sequential `fork` + `exec` of the same binary: the 16 AT_RANDOM bytes differ between the two children and from the parent's.
3. `fork` child reads its canary: equals the parent's (documents the expected shared canary; a difference would mean something re-randomized it).
4. With `RNG_LOCK` hooked, concurrent `getrandom` from two tasks: no duplicate outputs.
5. Under `-cpu qemu64` (unseeded): `getrandom(…, 0)` returns `-EAGAIN`; exec still succeeds and the warning line from K3 appears.
Test details belong to docs/RANDOM-FORK-TESTS.md.
