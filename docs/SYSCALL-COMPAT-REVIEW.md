<!-- SPDX-License-Identifier: MIT -->
# Syscall compatibility review (T014)

Reviewer: L10-W15. Findings are about the other workers' branches; nothing here edits their branches.
Evidence labels: HOST-ORACLE, HOST-MODEL, HOST-TOOL, QEMU. Nothing below was run in QEMU.

## 1. Framework: agent/L10-W10 @ 28c2f607

Reviewed `framework/axt.h`, `common.sh`, `selftest.sh`, `selftest/pass.c`, `selftest/neg.c`.
Ran `selftest.sh` from an extracted copy of the commit with `AXT_CACHE` pointed at my scratch dir:
all 10 checks PASS, rc 0 (HOST-ORACLE, as the script labels it; see F8). Probe programs of mine (HOST-TOOL, built with `AXT_CFLAGS`) produced F1, F2 and F3 below.

SPDX: present (MIT) on all 5 files. Core dumps: none seen; `selftest.sh:10` sets `ulimit -c 0`.

### Findings

| # | Sev | Where | Finding |
|---|---|---|---|
| F1 | high | axt.h:153-156, 248-267 | A test with no assertions passes. Probe `AXT_TEST(no_assertions) { }` printed `ok 1 no_assertions`, SUMMARY pass counted it. A test that forgot its checks, or one whose checks were deleted, looks identical to a real pass. Suggest counting EXPECT/ASSERT evaluations per test and reporting `not ok ... # no assertions` when the count is 0 and the test did not skip. Add a neg.c case. |
| F2 | high | axt.h:261 (`c->fn()`), 222-277 | A test that calls `fork` and lets the child return from the test body runs the rest of the runner in the child (duplicate `ok`/`SUMMARY` lines). In my probe the child reported `not ok` x2 and `SUMMARY fail=2`, but the parent still printed `SUMMARY pass=2 fail=0` and exited 0, so a failing child is invisible to the exit code. Fork/clone/vfork tests are in the subset (syscall.h:58-60). Suggest a documented helper (`axt_fork_child(fn)` that runs fn then `exit_group`s with 0/1 and never returns), and/or a pid check after `c->fn()` (`getpid() != runner_pid` => child escaped: exit_group(70) with a message). |
| F3 | med | axt.h:177-180, 206-208 | `AXT_SKIP` is reported `ok ... # SKIP`, and nothing distinguishes a legitimate skip from a test that always skips. A static `AXT_SKIP` in every path means zero coverage but a green run. My coverage matrix counts tests by marker, so it would count such a test. Suggest run-host.sh/run-qemu.sh print skip counts per group in the summary and the coverage doc be generated from results, not only from markers (planned: `coverage.py --results`). Skips should require a reason naming the missing feature (already a string) and be listed in the final report. |
| F4 | med | pass.c:22-24 | `six_args_regs` claims to check six-argument passing but calls `write` whose 4th-6th args are ignored; it cannot detect r10/r8/r9 being lost. Rename it (`six_arg_wrapper_compiles`) or test against a syscall that uses arg 4 (e.g. `pread64` offset in r10, `mmap`'s r8/r9: fd/offset). |
| F5 | low | pass.c:25-28 | `mem_helpers` can be optimized away or folded at -O1 (`memset` then `memcmp` of the same constants) and checks only equality of a copy of a constant fill. It tests the compiler more than the helpers. Use `volatile` sources or a different pattern per byte, and cover memmove overlap in both directions. |
| F6 | low | axt.h:23 vs 246 | Header comment says `# axt group <argv0>`, code prints `# axt group start`. Doc/code mismatch. |
| F7 | low | axt.h:147, 158-175 | Failure text embeds `__FILE__`, which is the absolute build path (`/home/<user>/.cache/...` in my run). Logs that go into reports/commits would carry local paths. Build with `-ffile-prefix-map=$ROOT=.` in `common.sh:7`. |
| F8 | low | selftest.sh:3, 27 | Label. The selftest checks the framework's behaviour with a host build; no host Linux behaviour is used as reference. That is HOST-TOOL by the label definitions. HOST-ORACLE should be reserved for syscall tests whose expected values are confirmed by running them on real Linux. Ask L10 which reading is intended. |
| F9 | low | selftest.sh:26 | "no core dump" check is vacuous because `ulimit -c 0` (line 10) means no core file can exist. The real signal check is the exit-status check at line 20 (`rc = 1`, a signal would be 128+n). Keep both but do not count line 26 as evidence. |
| F10 | info | axt.h:148-151, 202 | Comparisons cast to `long`: `AXT_EXPECT_GE` on a pointer/size_t return above 2^63 (e.g. a high mmap address) compares as negative. Fine for current uses; document it. |

### Checked and holding
- Failure detection: `neg.c` cases each produce `not ok` (selftest checks fail=5, `not ok` count 5). `AXT_ASSERT_*` returns early (checked by "not reached" grep).
- Leftover files: `leaves_file_in_scratch` is reported `not ok 5 ... left files in axt_dir`. Verified by my run.
- Exit code: 0 only when `axt_nfail == 0` (axt.h:276); failures from the scratch-root error path exit 1 (243).
- Stack alignment in `_start` (axt.h:279-280): `and $-16,%rsp` then `call` gives the ABI-correct rsp at `axt_start` entry.
- Touching outside axt_dir: the framework itself only creates and removes `<root>` and `<root>/tN`. The default root `/tmp/axt.<pid>` (axt.h:233) is outside the scratch rule if a runner starts it without argv[1]; run-host.sh must always pass a root under `~/.cache/axiovarn/`. Tests can of course write anywhere; review each test (see below).
- A crash (SIGSEGV) in a test kills the whole group with no SUMMARY line. The runner must treat a missing SUMMARY as failure. To check in run-host.sh when it lands.

## 2. Test groups (first pass)

Reviewed by reading every line, then building each group with the commit's own `AXT_CFLAGS` and running it
on the host under `strace -f` with core dumps off (`ulimit -c 0`), scratch under `~/.cache/axiovarn/L10-W15`.
Results of my runs (HOST-TOOL, not QEMU): memory 17 pass / 0 fail / 4 skip, process 45/0/3, file 56/0/1, identical to the
authors' numbers. In `strace` no path outside the scratch dir was touched (only `/nonexistent/...`, `/`, `""`, relative
symlink targets, and the deliberate bad pointer 1). `kill` was called only with signals 0, 9, 10, 15 on the own pid or children,
plus the two EINVAL probes (65, -1). Scratch dirs were empty afterwards. 144 parallel copies of the process group
on a 48-CPU host (3x oversubscribed): 0 failures, no orphans.
Expectations I could check against kernel/man-page behaviour matched Linux in all three groups (errno order, EFAULT with
pointer 1, EINVAL for unknown flags, ESPIPE, ENOTDIR, ELOOP, ftruncate EINVAL on directories, getcwd ERANGE, etc.).
All three sources have SPDX on line 1.

### 2a. memory: agent/L10-W13 @ a4bc93e2, `memory/memory.c`

| # | Sev | Where | Finding |
|---|---|---|---|
| W13-1 | med | memory.c:122, 257, 262, 310 | The four always-skip placeholders (`mmap_fixed_noreplace`, `msync`, `mlock`, `mremap_fixed`) carry `AXT-EVIDENCE: HOST-ORACLE`. They ran nothing. Label them `NONE (skipped)` as W11 does. Also `AXT-COVERS: msync` / `mlock` (255, 260) name syscalls outside the subset. Without `--results`, coverage.py would count these as covered mmap evidence. |
| W13-2 | med | memory.c:203-207 | Core-dump risk on a broken kernel: `AXT_EXPECT_EQ(MPROT(a, PG, RW), 0)` is an EXPECT, and the next line stores `p[1] = 'w'`. If mprotect fails the store faults (SIGSEGV kills the whole group, no SUMMARY). Use `AXT_ASSERT_EQ` at 205 (and 199 before the read at 200). |
| W13-3 | low | memory.c:166-170, 211-212, 234, 250 | Overflow cases only assert "is an error" (`ISERR`), not the errno. Documented in the comment at 21-22, acceptable, but they cannot catch a wrong errno. `AXT-ERRNO: ENOMEM\|EINVAL` (163) is not a parseable marker. |
| W13-4 | low | memory.c:49, 121, 163, 256, 261 | Free text in `AXT-ERRNO` lines; coverage.py ignores them and reports a problem. Use `syscall=ERRNO` only. |
| W13-5 | info | whole file | Not covered, worth adding: `mprotect` len 0 returns 0, `mremap` grow without MAYMOVE (ENOMEM when blocked), `MAP_SHARED|MAP_ANONYMOUS`, PROT_EXEC, `madvise` with other advice (musl's mallocng uses MADV_FREE/DONTNEED; see MUSL-STARTUP.md). |

### 2b. process/signals: agent/L10-W11 @ 83c56fc3, `process/process.c`, `process/run-host.sh`

| # | Sev | Where | Finding |
|---|---|---|---|
| W11-1 | high | process.c:446, 461 | Unbounded child loops (`for (;;) sleep_ms(50)`). If the kill under test does not terminate the child (the bug these tests exist to find), the parent blocks forever in `wait4` (452, 466) with no timeout, and if a harness kills the parent the children keep running forever (leaked busy sleepers on the host). Bound the loops (e.g. 100 iterations, then `child_exit(99)`) and put a `timeout` around the group in run-host.sh. |
| W11-2 | med | process.c:482, 218-221 | Timing races. 482: `sleep_ms(50)` before `kill(SIGUSR1)` assumes the child has installed its handler by then; if not, the default action kills the child and the test fails falsely (slow QEMU/TCG). 218-221: `wait4(WNOHANG) == 0` assumes the parent runs within the child's 300 ms sleep. Use a pipe handshake (child writes/blocks on a pipe) instead of sleeps. Not observed on the host (144 parallel runs). |
| W11-3 | med | process.c:195-199, 245-252 | Order dependence: `wait4(-1)` tests assume no children are left by earlier tests; an early return after a fork would make later results wrong. Suggest the framework check after each test that `wait4(-1, WNOHANG)` returns ECHILD (leak detection), see framework note below. |
| W11-4 | low | process.c:55-56, 87-88, 385 | Near-vacuous checks: `getppid() >= 0`, `getuid() >= 0`, `getgid() >= 0`, `(getpid() > 0) == 1` can only fail if the kernel returns an errno. |
| W11-5 | low | process.c:338, 344 | `execve_failure_keeps_process` is marked `AXT-ERRNO: execve=ENOENT` but discards the return value at 344. Assert `-AX_ENOENT` there. |
| W11-6 | low | process.c:315, 330, 535 | Magic numbers (`0x40 \| 0x1` for O_CREAT\|O_WRONLY, `17` for SIGCHLD) instead of `AX_O_*`. |
| W11-7 | info | process.c:7-25 | Stopgap constants (signals, SA_RESTORER, SIG_*, rlimit) belong in L05's `abi_types.h`; gap for L10 to relay. |
| W11-8 | info | process.c:504-515 | Good: the three skips are labelled `NONE (skipped)`. Their `AXT-COVERS` name syscalls outside the subset (rt_sigsuspend, waitid, tgkill), harmless. |

### 2c. file/VFS: agent/L10-W12 @ 60cad5ea, `file/file.c`

| # | Sev | Where | Finding |
|---|---|---|---|
| W12-1 | med | file.c:613 | `fstat(0, BADPTR)` expects EFAULT but depends on fd 0 being open. Verified: `file.bin <&-` fails `stat_errors` with got=-9 (EBADF). A QEMU init without stdin would fail the same way. Use an fd the test opened itself. |
| W12-2 | med | file.c:696 | `getcwd()` is compared with the string `axt_dir`. Verified: if the scratch root path goes through a symlink, getcwd returns the resolved path and `getcwd_chdir` fails (got=-1). Compare `stat` dev/ino of `.` and `axt_dir` instead. |
| W12-3 | low | file.c:576 | `st_mode & 0777 == 0600` depends on the process umask. |
| W12-4 | low | file.c:572-574, 568-590 | `stat_layout_and_fields` memsets the struct to 0xAA (572) but never checks that padding/unused words were zeroed or that timestamps were set, so it does not test "layout". `EXPECT_EQ(sizeof st, 144)` (574) is a compile-time constant. |
| W12-5 | low | file.c:57-1010 (49 marker lines) | `AXT-ERRNO` has bare errno names without `syscall=` on tests that cover several syscalls, so coverage.py cannot attribute error cases (it reports them and does not count them). Write `syscall=ERRNO`. Some tests also omit syscalls they use from `AXT-COVERS` (e.g. 121 omits `open`). |
| W12-6 | info | file.c:309-326 | `writev_total_overflow_DEVIATION` is labelled honestly (no host oracle) and coverage.py lists it separately as "no oracle". The comment's claim about how Linux clamps iov_len (314-318) is not something I verified. On the host it passes (EFAULT). |
| W12-7 | info | file.c:548-561 | `ioctl_tty_efault_if_tty` skips unless fd 0..2 is a tty; honest label at 551. Only QEMU serial will run it. |
| W12-8 | info | file.c:9-25, 653 | Local constants (F_*, AT_SYMLINK_NOFOLLOW, AT_EMPTY_PATH 0x1000, DT_*) are ABI gaps for L05. |

### 2d. Framework notes arising from these groups (for W10)
1. Leak detection: after each test the runner could call `wait4(-1, WNOHANG)`; anything but `-ECHILD` means the test leaked a child or zombie (W11-3).
2. `axt.h:31` says the scratch root "must exist or be creatable", but `mkdir` is not recursive: a missing parent gives `not ok 0 scratch-root ... errno=2` (verified).
3. Tests that fork need unbounded-wait protection: per-group timeout in run-host.sh (W11-1).

## 3. Framework re-review: agent/L10-W10-clean @ a761b7d1

Extracted the commit, ran with `AXT_CACHE` under my scratch dir, core off (HOST-TOOL unless noted):
`selftest.sh` 15/15 PASS (includes the new noscratch checks); `check-linux.sh` PASS and `--negative` PASS (the mutated header is rejected);
`run-qemu.sh` prints "QEMU userspace not available yet" and exits 3 (does not claim a pass);
`run-host.sh` with the three test groups passed explicitly: process 45/0/3, file 56/0/1, memory 17/0/4, TOTAL pass=118 fail=0 skip=8 (HOST-ORACLE as the script labels it).
SPDX on every new file. `scripts/run-qemu.sh` (what `run-qemu.sh` calls) refuses `-drive`, `-hda`, `-cdrom`, device paths and forces `-display none` (read at lines 15-38, 74, 86).

Status of my earlier findings: F1 (no-assertion test) fixed, verified by the `empty_test_no_assertions` negative case. F2 (fork child escaping) fixed: `axt_spawn` plus the getpid check in the runner, verified by `spawn_child_failure_detected` and `stray_child_returns_into_runner`. F4, F5 fixed (pread64/mmap really use r10/r8/r9; volatile function pointers stop folding; overlapping memmove both ways). F6 fixed. F7 fixed (selftest checks no `$ROOT` in output). F8 fixed (selftest is labelled HOST-TOOL). F9 fixed (vacuous check removed). F3 (a skipped test is green) is not addressed in the runner; see N3.

| # | Sev | Where | Finding |
|---|---|---|---|
| N1 | med | run-host.sh:11 | The default discovery finds nothing. `case $f in "$FW_DIR"/*) ;;` also matches `$FW_DIR/../process/process.c`, so every group is excluded. Verified: `run-host.sh` with no arguments prints `run-host: no group sources found` and exits 66 even with all three groups present; with explicit paths it works. The header (line 5) promises "default: every ../*/*.c". It fails closed (66), not a false pass. Fix: compare the resolved directory, e.g. `[ "$(basename "$(dirname "$f")")" = framework ] && continue`. |
| N2 | med | axt.h (runner), run-qemu.sh:38-41 | Leak check from my first note is not implemented: after each test `wait4(-1, WNOHANG)` should return `-ECHILD`, otherwise the test leaked a child or zombie and later `wait4(-1)` tests see it (process.c:195-199, 245-252). |
| N3 | med | axt.h:177-180, run-qemu.sh:38-41, run-host.sh:36 | A group of 100% skips is a pass: `SUMMARY pass=0 fail=0 skip=N` gives `ok` on the host and `PASS [QEMU]` in run-qemu.sh. With `AXT_NO_SCRATCH` plus `AXT_NEEDS_SCRATCH()` this becomes easy to hit. Require `pass > 0` per group (or an explicit allow-list) and print the skip count in the QEMU PASS line. |
| N4 | med | axt.h:36-40 (AXT_NO_SCRATCH), file.c:52, process.c:315, memory.c:131 | In `-DAXT_NO_SCRATCH` mode `axt_dir` is NULL and `axt_path()` returns -ENOSYS, but the existing groups do not call `AXT_NEEDS_SCRATCH()` and ignore `axt_path`'s result: file.c's `P(var,name)` macro (line 52) leaves `char var[300]` uninitialized and hands it to the kernel (`mkdir`, `unlink`, `rename`...), and several tests pass `axt_dir` itself (NULL) as a path. On a real kernel that is arbitrary-path syscalls from stack garbage, not a clean skip. I did not run this mode on the host for that reason. Each group must start its scratch-using tests with `AXT_NEEDS_SCRATCH()`, and `P()` should check the return value. |
| N5 | low | axt.h:31 | The comment still says the scratch root "must exist or be creatable"; `mkdir` is not recursive, a missing parent gives `not ok 0 scratch-root ... errno=2` (verified earlier). Say "its parent must exist". |
| N6 | low | axt.h (`axt_spawn`) | The child function is `int (*)(void)`, so `AXT_ASSERT_*` (which `return;`) cannot be used inside it; the compiler catches it, but say so in the header comment. |
| N7 | low | selftest/pass.c:22-34 | `six_args_regs` now needs file-backed `mmap`, `pwrite64`, `pread64`, `unlink` to work. Good as a host check; if the selftest is ever run in QEMU on an early kernel it will fail for kernel reasons, not framework ones. After `mmap` the read at `m[1]` is guarded only by the return value (a kernel that returns an address without a mapping makes it fault). |
| N8 | low | run-qemu.sh:13-16 | The guest protocol is labelled PROPOSAL, UNTESTED. Good; keep that label until an init exists. The script correctly requires SUMMARY lines, no `not ok`, and rc 33. |

## 4. W08 inventory: agent/L10-W08-clean @ b571eba9

Files: `userspace/tests/syscall-compat/inventory/inventory.py`, `docs/SYSCALL-COMPAT-INVENTORY.md`. Diff against its merge base is exactly these two files.
Ran with `GIT_DIR` pointing at this repo (the tool reads the pinned commit with `git show`): `--check` ok, `--verify-numbers` ok (226 checked, includes the proposals table).
Spot checks against the pinned commit `ff4fbc54`:
- 51 `REG(AX_SYS_...)` lines in `kernel/syscall/handlers.c`: matches the doc's "51 of 105 have a handler".
- The 8 QEMU-marked numbers (1, 16, 20, 39, 57, 60, 61, 169) are exactly the numbers `tests/qemu/syscall-ring3/selftest.c` issues; the doc's table lists write, ioctl, writev, getpid, fork, exit, wait4, reboot. W08's serial log exists at `~/.cache/axiovarn/L10-W08/ring3/serial.log` and ends with `AXV-TEST PASS syscall.ring3_dispatch`. I did not rerun QEMU. The doc labels it a stub backend, which is honest.
- "Backend: none" is correct because `kernel/syscall/ops_wire.c` compiles to nothing until `<ax/proc.h>` exists, and that header is absent at `ff4fbc54` (verified with `git cat-file`).

| # | Sev | Where | Finding |
|---|---|---|---|
| W08-1 | low | docs/SYSCALL-COMPAT-INVENTORY.md "How to read this" | A reader who opens `ops_wire.c` sees `.getpid = ax_proc_sys_getpid`, `.fd_close = ...` and will think those backends are wired, contradicting "none @ff4fbc54". Add one sentence: wiring is guarded by `__has_include(<ax/proc.h>)`, which is absent at the pinned commit. |
| W08-2 | low | doc, QEMU column | "yes, stub backend" means the number is issued by the selftest, not that the syscall's behaviour is verified; e.g. `getpid` is a constant stub. The legend says so; consider a column header "issued in QEMU test (stub)". |
| W08-3 | low | inventory.py:23-27 | Priorities and categories are hand-curated from reading musl; the header says so, fine. The generated markdown has no SPDX line (the .py has one). |

## 5. W09 policy: agent/L10-W09 @ 06eb04a3

Files: `docs/SYSCALL-COMPAT-POLICY.md`, `userspace/tests/syscall-compat/scan-toybox.py`. SPDX on both.
Independent reproduction (HOST-TOOL): the `--self-test` passes; I extracted `toybox-0.8.12.tar.gz` (sha256 `ad88a921...fd2e`, equal to the pin quoted in the doc; provenance still trust-on-first-use) into my scratch and ran the scan against the repo's `syscall.h`: 185 default-y commands, 3 other, 52 pending; T1 reaches 135 syscalls, 74 not in the subset (57 direct); per-syscall counts `mknodat` 6, `fchownat` 5, `utimensat` 5, `linkat` 4, `symlinkat` 4, `sync` 4, `sysinfo` 4, `syslog` 4, `mount` 3 all match the table in section 2. musl claims checked in `musl-1.2.6`: `poll` at startup (`__libc_start_main.c:45-48`), `tkill` in `raise.c:10`, `pthread_kill.c:13`, `abort.c`.

| # | Sev | Where | Finding |
|---|---|---|---|
| W09-1 | med | POLICY section 3 (lines 65-79) | The test classes (ORACLE, SPEC, DEVIATION, PARTIAL-IN/OUT, ENOSYS, LAYOUT) must be declared "in its name or header comment", but none of the tests on W11/W12/W13 declares a class and `coverage.py` has no field for it. Either add an `AXT-CLASS:` marker (I can parse it) or drop the requirement. Also "ORACLE ... the test itself runs in QEMU, expected values generated on host" differs from what the tests do (they run on the host and are labelled HOST-ORACLE); reconcile the wording with the four evidence labels the project uses. |
| W09-2 | low | POLICY section 5 step 4 and 6 (lines 95-97) | Stale: step 6 says the inventory tool name is not fixed; it is `inventory.py` (W08). Step 4 should name the `AXT-*` markers and `coverage.py --check`. |
| W09-3 | low | POLICY lines 38, 101, 110 | `tkill`/`tgkill` are described as missing from the subset; L10 says L05's merge11 adds them. Re-date or re-check after that merge. |
| W09-4 | info | POLICY section 8 | The provenance caveat for the toybox tarball is stated plainly (hash equals the pin, not independently verified). Good. |

## 6. Assembled run over the clean tips

Tips: framework `agent/L10-W10-clean` a761b7d1, memory `agent/L10-W13-clean` 5140819b, process `agent/L10-W11-clean` c87832e0,
time `agent/L10-W14-clean` f538eeb6, file `agent/L10-W12-clean` fa5794a4. Built and run with the framework's own `run-host.sh` on the host (HOST-ORACLE, not QEMU), headers from the framework branch:
file 56/0/1, memory 17/0/4, process 45/0/3, time 49/0/9, TOTAL pass=167 fail=0 skip=17.
`coverage.py --results` over those results, with the **current main** `syscall.h` (107 subset entries): 184 tests, **77 syscalls covered, 30 uncovered**, 1 test with no oracle (`writev_total_overflow_DEVIATION`), 0 failing.
Uncovered: flock, getdents, fchdir, chmod, fchmod, chown, fchown, lchown, umask, times, setuid, setgid, setreuid, setregid, getgroups, setgroups, rt_sigsuspend, sigaltstack, arch_prctl, setrlimit, reboot, futex, set_tid_address, mkdirat, unlinkat, renameat, readlinkat, fchmodat, faccessat, set_robust_list.
Skipped tests counted as uncovered: ioctl_tty_efault_if_tty (no tty on the host), mmap_fixed_noreplace, mremap_fixed, rt_sigsuspend_not_in_subset.

Findings fixed since the first pass: W13-1 (skips relabelled NONE), W13-2 (ASSERT on mprotect), W11-1 and W11-2 (bounded child loops, pipe handshakes). Still open on these tips:

| # | Sev | Where | Finding |
|---|---|---|---|
| R1 | high | tips vs main c01fbaf0 | Against **current main headers** only memory builds. `axt_linux.h:36` redefines `ax_fd_set`, which `abi_types.h:458` on main now defines (two anonymous structs are distinct types: "conflicting types for ax_fd_set"), and `process.c:363` uses `struct ax_ksigaction`, which main renamed `ax_sigaction` (abi_types.h:61). file, process and time fail to compile. Verified by compiling with the framework's flags and main's `kernel/include`. The stopgap header must drop what L05 has added (its own comment says so) and process.c must follow the rename before Archie merges. |
| R2 | med | file.c:633 (W12) | `fstat(0, BADPTR)` still depends on fd 0 being open (fix announced, not on the tip). |
| R3 | med | file.c:720 (W12) | `getcwd` is still compared with the string `axt_dir` (fails when the scratch path goes through a symlink). |
| R4 | med | process.c (W11), memory.c (W13), time.c (W14) | Only file.c uses `AXT_NEEDS_SCRATCH()` (47 times). The other groups do not, see N4 (matters only for `-DAXT_NO_SCRATCH`). |
| R5 | low | process.c, W11 | `rt_sigsuspend_not_in_subset` and probably `setrlimit` placeholders are stale: both are in main's subset now (setrlimit is uncovered). Replace the placeholder with a real test or relabel. |
| R6 | low | memory.c:163 (W13) | `AXT-ERRNO: ENOMEM\|EINVAL` is still not a parseable marker. |
| R7 | low | file.c, 38 lines (W12) | Bare errno names without `syscall=` on multi-syscall tests: per-syscall error coverage is not credited for those cases (reported in Marker problems). |
| R8 | med | run-host.sh:11, run-qemu.sh (W10) | N1 (default discovery finds no group), N2 (no leak check), N3 (all-skip group passes) still apply to a761b7d1; L10 says a timeout commit is coming. |

## 7. State on main cc7178f8 (wave 1 merged)

Checked against the merged tree (HOST-TOOL for source reading; HOST-ORACLE for the run, not QEMU). `run-host.sh` with default discovery builds and runs all four groups: file 56/0/1, memory 19/0/2, process 49/0/2, time 49/0/9, TOTAL pass=173 fail=0 skip=14. Every group also compiles with the framework flags plus `-Werror` against main's own headers (R1 is gone: `axt_linux.h` is a shim over `abi_types.h`, 2133b82f).
`coverage.py` on main: 109 syscalls in the subset, 187 tests, **80 covered, 29 uncovered**, 1 no-oracle test (`writev_total_overflow_DEVIATION`), 0 failing, **0 marker problems**; the matrix is identical with and without `--results`.

Status of the open findings (sections 3 and 6):

| # | Status on main | Evidence |
|---|---|---|
| R1 headers do not build against main | fixed | 2133b82f shim; all four groups build with `-Werror` |
| R2 `fstat(0, BADPTR)` | fixed | file.c:640 now uses `dfd`; added with the group in 4ff3ed03 |
| R3 `getcwd` compared with `axt_dir` | fixed | file.c uses `stat` of both paths and the length check (4ff3ed03) |
| R4 `AXT_NEEDS_SCRATCH()` only in file.c | **open**, low | process, memory, time have no call; matters only for `-DAXT_NO_SCRATCH` (b8e9ea08 added that mode) |
| R5 stale `rt_sigsuspend`/`setrlimit` placeholders | fixed | real tests in process.c (41c0116d); `tgkill_not_in_subset` is now stale instead (tkill/tgkill have handlers) |
| R6 `AXT-ERRNO: ENOMEM\|EINVAL` | **open**, low (memory.c:171) | the test asserts only that the call fails, so no errno is pinned; coverage.py now accepts `A\|B` as "either, neither counted" so it is no longer a marker problem. W13 should either assert one errno or drop the marker |
| R7 bare errno names on multi-syscall tests | fixed | no bare `AXT-ERRNO:` in file.c; 0 marker problems |
| R8 / N1 default discovery finds no group | fixed | 706e8ab5 (and the run above uses it) |
| N2 no child leak check | fixed | 77cbc59f (`wait4(-1, WNOHANG)` check, axt.h:228-233) |
| N3 all-skip group passes | fixed | dbc2c208 (`AXT_ALLOW_ALL_SKIP=1` overrides) in run-host.sh and run-qemu.sh |
| N4 groups ignore `axt_path` result in NO_SCRATCH mode | open, low | same as R4 |
| N5 scratch-root comment | fixed | 77cbc59f (axt.h:31 now says the parent must exist) |
| R8 timeout | fixed | 102c7a0f (`AXT_TIMEOUT`, kills the process group) |
| N6 (`axt_spawn` child cannot use ASSERT), N7, N8 | not re-checked | cosmetic |

W10-W13 earlier findings (F1-F10, W11-n, W12-n, W13-n) were re-verified in section 3 and 6 on the clean tips; the merged sources contain those fixes.
New for this wave: `coverage.py` has no group-specific code; it picks up every directory under `syscall-compat/` except `framework` and `coverage`, so a `socket/` group (T033) needs no change (see the self-check in the coverage doc header: a group directory only has to carry `AXT-*` markers).

## 8. Core-dump audit and static scan

L10 asked for an audit of every host fault path (a SEGV on the host pops a coredump notification on the desktop). Static reading of file, memory, process, time and the framework at cc7178f8 found no path that can fault when the kernel behaves as on Linux, and no core-dumping signal is sent (HOST-TOOL). Residuals: the vfork test (process.c, replaced on agent/L10-W11-clean3 1b07dfb2), the `d_reclen == 0` loop at file.c:992-995 (hang, not a crash; goes to W12), and a wrong `install()` restorer would SIGSEGV on handler return.
`coverage.py` now keeps this from regressing: every `.c`/`.h` under `syscall-compat/` (except `coverage/`) is scanned with comments and literals blanked for SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL, SIGQUIT, SIGSYS, SIGXCPU, SIGXFSZ, SIGTRAP (also `AX_` prefixed), `abort(`, `raise(` and `__builtin_trap`. A hit is printed as file:line and fails `--check`; `--negative` plants violations in a scratch copy and requires them to be found (and comments/strings to be ignored). There is no allowlist. Limits: numeric signals (`kill(pid, 11)`) and computed values are not caught, and the scan proves nothing about runtime faults such as a bad pointer dereference.

## Checklist used per branch
1. Does every test assert something on the syscall it claims in `AXT-COVERS`? 2. Hardcoded or constant-true checks? 3. Could the test dump core (raise SIGSEGV/SIGABRT/SIGFPE, null deref, bad pointer without a syscall to catch it)? 4. Does the expected value match the man page on Linux, including errno order of checks? 5. Writes only under `axt_dir`/scratch? 6. SPDX line? 7. Marker evidence label honest (QEMU only if run in QEMU)? 8. Skips justified?
