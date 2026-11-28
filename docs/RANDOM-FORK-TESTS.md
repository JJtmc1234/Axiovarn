<!-- SPDX-License-Identifier: MIT -->
# Test plan: RNG behaviour across fork, clone and exec

Author: L16-W10. Written against main 59dddc80. Companion design doc by L16-W09: docs/RANDOM-FORK.md on agent/L16-W09-randfork (read at that branch; its section "Checks to run once forks work" is mapped in the table at the end of this file). Status: PLAN ONLY. No test below has been written or run by this change. Nothing here claims a result.

## What main has today (read from the tree, not run)
- `ax_rng_getrandom(buf, n, flags)` in kernel/core/random.c, contract in kernel/include/ax/random.h. One global pool, no per-process state, so fork and clone cannot duplicate RNG state by themselves. `n` max 256, flags `AX_RNG_NONBLOCK` 1, `AX_RNG_RANDOM` 2, `AX_RNG_INSECURE` 4.
- `ax_do_getrandom` in kernel/syscall/handlers.c: validates flags, rejects RANDOM|INSECURE together (-EINVAL), checks the user range, chunks by 256 and calls `OPS->random_fill`. Host-tested via tests/host/syscall/ with a contract stub (ax_random_contract.h), not the real RNG.
- kernel/syscall/ops_wire.c names `.fork = ax_proc_sys_fork` and `.clone = ax_proc_sys_clone`, but I found no definition of either on main (`git grep` shows only the wiring lines). **So fork and clone cannot run in QEMU from main yet** (L05 dependency). Per W09's note, fork/clone live on `agent/L05-W11-main1` and exec on `agent/L05-W13-main1`, not merged; I did not read those branches.
- `usermode_stack.c` writes AT_RANDOM pointing at 16 caller-supplied bytes (`random16`). I found no caller on main that fills `random16` from the RNG. **AT_RANDOM freshness per exec is therefore untestable end to end yet** (L05 dependency: the exec path must call the RNG).
- `OPS->random_fill` is declared but I did not find it assigned to `ax_rng_getrandom` on main. If it is unassigned, `getrandom` returns ENOSYS. Check before any QEMU run.

## Design facts the tests must respect
1. Parent and child share one kernel pool, so getrandom differs between them only because the pool output advances. Test that, not "separate pools".
2. After fork the child's memory, including the 16 AT_RANDOM bytes on its stack, is a copy of the parent's. **Identical AT_RANDOM bytes in a fork child are expected** (same as Linux). A test must not require them to differ after fork. They must differ after exec (fresh stack build).
3. A stack canary or user PRNG seeded from AT_RANDOM is shared by fork children. That is a userspace caveat, not a kernel bug; document it, don't fail on it.
4. Unseeded (below 256 credited bits) without `AX_RNG_INSECURE` gives -EAGAIN. Under `-cpu qemu64` TCG this is the expected state; KVM `-cpu host` and TCG `-cpu max` seed (see docs/RANDOM.md). QEMU tests must read the `random: seed_state=` line and branch on it, never assume seeded.
5. A "differs" check on N random bytes has false-fail probability 2^(-8N) for equal-length compares. Use N >= 16. Do not use statistical claims; these tests show distinctness, not randomness.

## Safety rules for every test here
Host binaries call `prctl(PR_SET_DUMPABLE, 0)` first in main (use tests/host/random/nodump.h) and run with `ulimit -c 0`. QEMU only, never a physical disk. Scratch under ~/.cache/axiovarn/L16-W10/. Kill only with SIGTERM or SIGKILL.

## Tests

Legend for "Where": **host-now** = runnable on the host with what is on main; **host-needs-L05** = host-testable only once L05 provides the fork/exec code with a host seam; **QEMU-needs-L05** = needs the syscall dispatcher wired to the real RNG plus a working fork, exec and a ring 3 test program.

### A. ax_rng_getrandom cases (flag, n, unseeded)
All **host-now**. Build as tests/host/random/run.sh does (random.c + test file, -O0, -O2, ASan/UBSan). Many already exist in tests/host/random/test_getrandom.c; the action is to confirm coverage and fill gaps, not to duplicate.

| ID | Setup | Call | Pass criteria |
|---|---|---|---|
| A1 | `rng_init()`, unseeded | flags in {0,1,2,3} (no INSECURE), n=32 | returns -AX_EAGAIN for every flag value, buffer left byte-for-byte untouched (sentinel fill), `rng_seed_state()` still 0 |
| A2 | weak: `rng_add_entropy(x,1,1)` | flags 0 and NONBLOCK, n=16 | -AX_EAGAIN, buffer untouched, state still 1 |
| A3 | unseeded | INSECURE (alone and with NONBLOCK, with RANDOM), n=64 | returns 64, more than 50 of 64 bytes differ from sentinel, bytes beyond n untouched, state unchanged, two successive calls differ (memcmp != 0), secure call afterwards still -EAGAIN |
| A4 | seeded (256 credited bits) | flags 0, NONBLOCK, RANDOM, n=1, 16, 255, 256 | returns n exactly, bytes past n untouched |
| A5 | seeded | n=257, 300, SIZE_MAX | -AX_EINVAL, buffer untouched |
| A6 | seeded | n=0 with valid and with NULL buf | returns 0 without writing; NULL with n=0 must not fault |
| A7 | seeded | buf=NULL, n=16 | -AX_EINVAL |
| A8 | seeded | unknown flag bits (0x8, 0xff) | document the observed result. The backend contract says only the caller (ax_do_getrandom) validates flags; the plan expects ax_do_getrandom to return -EINVAL and the backend to be unspecified. Do not assert backend behaviour for unknown bits unless L16-W02 states it |
| A9 | seeded, then `rng_init()` | getrandom | goes back to -EAGAIN (reset to unseeded). Early-boot only function: test is host-only |
| A10 | seeded | `ax_do_getrandom` via host syscall harness, n=700 | returns 700 as 256+256+188 chunks; first chunk error with total 0 returns the error; later chunk error returns bytes so far. Needs the real `ax_rng_getrandom` plugged in as `random_fill` in tests/host/syscall (today it uses a stub) |
| A11 | seeded | `ax_do_getrandom` flags RANDOM|INSECURE | -EINVAL (mutually exclusive in handler) |

### B. Sequence never repeats
| ID | Where | Test | Pass criteria |
|---|---|---|---|
| B1 | host-now | seeded, 10000 calls of 32 bytes, store all | no two outputs equal (full compare after sort or hash set). Exact repeat probability is 2^-256 per pair, so any repeat is a bug |
| B2 | host-now | same, but call with n=16 and 1 interleaved, across a reseed (add 256 credited bits mid run) | still no repeat; no output equals the previous call's output; no output is all zero |
| B3 | host-now | two calls back to back vs one call of double size | the two 32-byte halves are not equal to each other (a counter that fails to advance within a call would show here) |
| B4 | host-now | INSECURE path, unseeded, 1000 calls of 32 bytes | no repeat. This is the weak path; the test says distinct only, never "random" |
| B5 | QEMU-needs-L05 | ring 3 program calls `getrandom` 1000 times, n=32, prints each as hex to serial | host-side script on the serial log finds no duplicate line. Skip (not pass) if `seed_state` is not seeded and the program was not using INSECURE |

### C. getrandom after fork differs between parent and child
| ID | Where | Test | Pass criteria |
|---|---|---|---|
| C1 | host-now (model) | no real fork on the host. Simulate with two callers on one pool: caller P draws 32 bytes, "child" caller C draws 32 bytes, both seeded | P bytes != C bytes, repeated 1000 times, never equal. This shows the shared pool advances; it does not test the kernel fork |
| C2 | QEMU-needs-L05 | ring 3 program: `pid = fork()`; both processes call `getrandom(buf,32,0)` and write `P:<hex>` / `C:<hex>` lines to serial; parent `waitpid`s child, exits 0 | the two hex strings differ, child exit status 0, parent got the pid of the child. Run 20 times (fresh boot not needed): all 20 pairs differ |
| C3 | QEMU-needs-L05 | same with `clone` using the flags L05 supports for a new thread (shared VM) and for a new process (no CLONE_VM) | thread case: two threads' draws differ; process case: as C2. Record which flags were exercised |
| C4 | QEMU-needs-L05 | fork storm: parent forks 8 children, each draws 32 bytes, all print | 9 draws pairwise distinct. Needs SMP-safe pool access: only meaningful if `RNG_LOCK` is a real lock on SMP; on one CPU it passes trivially and the log must say CPU count |
| C5 | QEMU-needs-L05 | child draws before parent returns from fork and vice versa (order swapped via yield) | distinct in both orders. Detects a bug where the pool or a per-task cache is snapshotted at fork |
| C6 | QEMU-needs-L05 | parent draws 16 bytes X before fork; child draws immediately after fork | child's bytes != X and != parent's post-fork draw |

### D. AT_RANDOM differs per exec
| ID | Where | Test | Pass criteria |
|---|---|---|---|
| D1 | host-now | existing tests/host/usermode/test_usermode_stack.c checks the AT_RANDOM entry type and that the 16 bytes passed in appear at the pointed address | confirm it does; add a case with two different `random16` inputs showing two different stack contents. Proves the builder copies its input, not that exec supplies fresh bytes |
| D2 | host-needs-L05 | exec path (L05) with a host seam: call it twice with a real seeded pool, capture `random16` handed to the stack builder | the two 16-byte values differ, not all zero, not equal to a prior getrandom output. Needs the exec code to call the RNG; today nothing does |
| D3 | QEMU-needs-L05 | ring 3 program reads auxv (walk past envp NUL) and prints the 16 bytes at AT_RANDOM; run it 5 times via exec from a launcher | all 5 distinct, none all zero. The AT_RANDOM pointer must be inside the stack mapping and 16 bytes readable |
| D4 | QEMU-needs-L05 | child forks then execs the same program | AT_RANDOM of the exec'd image differs from the pre-exec (forked) image's AT_RANDOM and from the parent's |
| D5 | QEMU-needs-L05 | fork only, no exec: child prints AT_RANDOM | **equal to parent's** (design fact 2). This is an expectation test, not a bug test. If L05 chooses to re-randomise it, update the plan and say so |
| D6 | QEMU-needs-L05 | exec when the pool is unseeded (`-cpu qemu64`) | per W09 K3 and L05's confirmation: exec calls `ax_rng_getrandom(buf,16,0)`; on -EAGAIN it retries with INSECURE and prints exactly ONE warning line per boot, "AT_RANDOM from an unseeded pool"; any other error fails the exec with that errno. Pass = exec succeeds, the warning line is present exactly once even after several execs, a forced non-EAGAIN error (host seam, D2) makes exec fail with that errno, bytes not all zero and differ between two execs. The test records that these bytes are predictable and make no secrecy claim |

### E. Not covered, listed so nobody assumes it
- VM snapshot restore or QEMU clone: a restored VM resumes the same pool state (docs/RANDOM.md says reseed-after-restore is not implemented). A test would boot, snapshot, restore twice, draw getrandom, and expect different bytes. It will FAIL today. Listed as a known gap for L16, not a test to schedule.
- Statistical quality of the output.
- Blocking getrandom: not implemented (no waitqueue); `NONBLOCK` and plain calls both return -EAGAIN when unseeded.
- Real hardware.

## Summary: what can run when
- **Now, on host:** A1 to A9, B1 to B4, C1, D1, F2 (check and extend existing tests/host/random/ and tests/host/usermode/). A10 and A11 now if tests/host/syscall can link the real `ax_rng_getrandom` instead of the stub.
- **Needs L05 code, host seam:** D2.
- **Needs L05 dispatcher wired to the RNG, fork/clone and exec, plus a ring 3 test program, in QEMU:** B5, C2 to C6, D3 to D6, F1, F3.

### F. Added from W09's spec: canary and concurrency
| ID | Where | Test | Pass criteria |
|---|---|---|---|
| F1 | QEMU-needs-L05 | fork child reads its stack canary (first 8 bytes of `__stack_chk_guard` or the TLS canary slot, via a small ring 3 program that prints it) | equals the parent's. Documents the shared canary (W09 design fact). If it differs, something re-randomised it: report, don't silently accept |
| F2 | host-now | RNG_LOCK concurrency. Build random.c with `RNG_LOCK`/`RNG_UNLOCK` defined as a pthread mutex (tests/host/random/lock_hook.h and test_lock.c already exist; extend them), 2 and 4 threads each draw 10000 x 32 bytes | no duplicate 32-byte output across all threads. Run under ThreadSanitizer too. Control: the same test with the default no-op lock is a race and may or may not show duplicates; it is nondeterministic, so it is a demonstration run, not a pass/fail gate, and the doc must not claim it fails reliably |
| F3 | QEMU-needs-L05 | two kernel tasks (or ring 3 processes) hammer getrandom with preemption on, `RNG_LOCK` = irqsave | no duplicate outputs. Single CPU only until SMP exists; log says CPU count. A single-CPU pass shows the hook is wired, not that SMP is safe |

## Mapping of W09's five checks
| W09 check | Plan IDs |
|---|---|
| 1. parent and child getrandom(32, 0) differ, repeated | C2, C5, C6 (not all zero added to the C2 criteria); host model C1 |
| 2. two fork+exec of same binary: AT_RANDOM differs between children and from parent's | D3, D4 (D4 extended: compare both children and the parent) |
| 3. fork child canary equals parent's | F1, D5 |
| 4. concurrent getrandom with RNG_LOCK hooked, no duplicates | F2 (host), F3 (QEMU) |
| 5. `-cpu qemu64`: getrandom(…, 0) = -EAGAIN, exec still succeeds, K3 warning appears | A1 (host), D6 (QEMU) |

## Prerequisites for every QEMU test (state on main, as confirmed by L05)
- fork and clone are inert on main: proc.h is not on main, so ops_wire.c compiles to nothing. No fork/clone test (C2-C6, D4, D5, F1) can run until proc.h and the fork/clone code are merged.
- No boot code installs any `ax_syscall_ops`, so ring 3 gets ENOSYS for every syscall, `getrandom` included, until a boot ops table exists. This blocks B5 as well. Each QEMU test must first print a precondition line (ops table installed, `getrandom` not ENOSYS); if it is absent the test is SKIP with that reason, never PASS and never FAIL.
- Exec fills AT_RANDOM as described in D6.

## Dependencies on L05 (to be relayed by L16)
1. Define and wire `ax_proc_sys_fork` and `ax_proc_sys_clone` (referenced in ops_wire.c, not defined on main).
2. Assign `OPS->random_fill = ax_rng_getrandom` at boot, or `getrandom` returns ENOSYS.
3. Make exec fill AT_RANDOM from `ax_rng_getrandom(buf,16,0)`, falling back to INSECURE plus one warning line when unseeded (W09 K2/K3; the exec_glue.c stopgap on agent/L05-W13-main1 is not cryptographic).
3b. Define `RNG_LOCK`/`RNG_UNLOCK` (irqsave) for the build of random.c (W09 K1).
4. A way to run a ring 3 program that prints to serial (tests/qemu/syscall-ring3 is the closest existing harness; it is not fork-capable on its own).

## Pass/fail reporting rules for QEMU runs
Each run keeps its serial log under ~/.cache/axiovarn/L16-W10/ and records exit code (33 pass via isa-debug-exit), accel and `-cpu`, `seed_state`, and CPU count. A case whose precondition is absent (not seeded, fork missing) is reported SKIP, never PASS. A test that passed with no failing control is not proof: each QEMU test should be run once against a deliberately broken kernel (for C2: child reseeded to the parent's pool copy; for D3: constant `random16`) and must FAIL there.
