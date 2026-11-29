<!-- SPDX-License-Identifier: MIT -->
# T045 spawn-compat: plan note (clone VM|VFORK|SIGCHLD, wait4 __WCLONE)

Status: PLAN ONLY, no code (L05/Archie: no code before the notes are merged). Author L05-W11, 2026-11-28, written against main 9868dd62 (the cited kernel/syscall, kernel/exec, kernel/sched paths are unchanged on main 0e3085ad). Labels: **HOST-MEASURED** = observed on the host kernel (Linux 7.2.15, x86_64) with strace or a tiny program, on 2026-11-28; **CURRENT[sig1f]** = read in `kernel/proc` on the unmerged branch `agent/L05-W11-sig1f` (d266c04d); `kernel/proc` is NOT on main; **CURRENT[musl]** = read in the pinned musl 1.2.6 source tree; **BELIEVED** = recalled, not probed; **DECISION** = proposed here for review. Companion: `docs/THREADS-DESIGN.md` (branch `agent/L05-W11-threadsdesign-clean`, section 8 lists every musl `clone` caller with file:line).

## 1. Why, and what it does NOT touch
musl 1.2.6 `posix_spawn` calls `__clone(child, stack+sizeof stack, CLONE_VM|CLONE_VFORK|SIGCHLD, &args)` (`src/process/posix_spawn.c:198-199`, CURRENT[musl]); `system()` (`src/process/system.c:35`) and `popen()` (`src/stdio/popen.c:41`) go through it. The `faccessat` fallback uses `__clone(..., 0, ...)` and `__sys_wait4(pid, &status, __WCLONE, 0)` (`src/unistd/faccessat.c:50,56`). On the sig1f proc the check `flags & ~AX_CLONE_SUPPORTED` (`proc.c:175`, CURRENT[sig1f]; `AX_CLONE_SUPPORTED` = VM|FILES, `proc.h:31`) returns -EINVAL for flags 0x4111, and `wait4_locked` (`proc.c:279`) rejects option bit 0x80000000. So `system()`, `popen()` and `posix_spawn()` fail with EINVAL, and the faccessat fallback fails.
What it does NOT touch (T010 inventory, answered for L05): dash 0.5.12 calls `fork()` (`jobs.c:952`) and `vfork()` (`jobs.c:971`, from `vforkexec`, called at `eval.c:902`); musl's `vfork` on x86_64 is the arch asm `src/process/x86_64/vfork.s` (`mov $58,%eax; syscall` = the `vfork` syscall 58; the generic `src/process/vfork.c` with `SYS_fork` is used only where no asm exists; CORRECTION of my earlier message to L05, which said SYS_fork), so dash needs the `vfork` syscall. CURRENT[main]: `ax_do_vfork` is registered (`kernel/syscall/handlers.c`, REG AX_SYS_vfork) and forwards to the fork op; CURRENT[sig1f]: that gives copy semantics and the parent is NOT suspended, which is safe for dash's `vforkexec` only because the child gets a COPY of the address space. `rg` finds NO `posix_spawn`, `popen`, `system(` or `clone(` in dash's `src/*.c` (source tree of W05's build, read-only). toybox 0.8.12 as pinned has `CONFIG_TOYBOX_FORK=y` (`userspace/tools/toybox.config`, main), so `xfork()` is `fork()`; the enabled applets are TOYBOX LS CAT ECHO MKDIR (`userspace/tools/applets.list`, main) and none of them spawns; `xpopen` is used only by `cpio`, which is not enabled. So the T010 shell path needs fork, execve and wait4, not spawn-compat: this task serves other programs built against musl that call `system()`, `popen()` or `posix_spawn()`, and later busybox-class tools. Strace inventory of the shell's own syscalls: `docs/SHELL-DECISION.md` (main, W05's measurements: 23 calls non-interactive plus ioctl, getdents64, getcwd, setpgid, getpgid, kill, rt_sigsuspend, chdir, read interactive); none is `clone`.

## 2. Host measurements (HOST-MEASURED)
Method: tiny static programs compiled against the pinned musl 1.2.6 headers and the `libc.a`/crt files from W04's build of that tree, run under `strace -f -e trace=clone,clone3,fork,vfork,execve,wait4,exit_group` and, for wait semantics, raw `syscall(SYS_clone, ...)` programs; `ulimit -c 0`, a private `mktemp -d` under the agent's cache directory, no crashes. No coredump from these runs (`coredumpctl` shows only older entries from other agents' host tests).
| probe | result |
|---|---|
| `posix_spawn("/bin/true")` | one `clone(child_stack=..., flags=CLONE_VM\|CLONE_VFORK\|SIGCHLD)`; the parent's clone call returns only AFTER the child's `execve` ("clone resumed" is printed after the child's `execve(...) <unfinished>`); then `wait4(pid)` finds an exit status 0; SIGCHLD delivered |
| `posix_spawn` of a NON-EXISTENT path | child `execve` = -1 ENOENT, child `exit_group(127)`, and the parent's clone returns only AFTER that exit (strace order: `exit_group(127)`, then "clone resumed"); `posix_spawn` returns ENOENT (musl reads the errno from its pipe); `wait4` reaps status 127. A FAILED exec does NOT release the vfork parent: the child's EXIT does |
| `system("true")`, `popen("true")` | identical to posix_spawn: clone 0x4111, then `execve("/bin/sh", ["sh","-c","true"])` |
| `fork()` | `fork` syscall (no clone) |
| `vfork()` | `vfork` syscall (58), matching `src/process/x86_64/vfork.s` in the musl source |
| `pthread_create` | one `clone` with VM, FS, FILES, SIGHAND, THREAD, SYSVSEM, SETTLS, PARENT_SETTID, CHILD_CLEARTID and 0x400000 (CLONE_DETACHED) |
| raw `clone(exit_signal = 17)` then `wait4(pid, 0)` | found, status 0x500, SIGCHLD delivered once |
| raw `clone(exit_signal = 0)`; also 10 (SIGUSR1) and 64 | `wait4(pid, 0)` returns -1 ECHILD although the child is a zombie; `wait4(pid, __WCLONE)` finds it (status 0x500). Exit signal 0: the parent receives NO signal; exit signal 10: the parent receives SIGUSR1, no SIGCHLD |
| raw `clone(exit_signal = 65)` | -1 EINVAL (valid range 0..64) |
| `wait4(pid, __WCLONE)` for a child with exit signal 17 | -1 ECHILD (`__WCLONE` waits ONLY for "clone children", those whose exit signal is not SIGCHLD) |
| LIVE child with exit signal 0 | `wait4(pid, WNOHANG)` -> -1 ECHILD; `wait4(pid, WNOHANG\|__WCLONE)` -> 0 (exists, not exited); `wait4(-1, WNOHANG)` with only such children -> -1 ECHILD. Eligibility is static, not "has it exited" |
| `clone(CLONE_VFORK\|SIGCHLD)` WITHOUT CLONE_VM | accepted; the parent resumes when the child exits |
| `clone(CLONE_SIGHAND\|SIGCHLD)` without VM | -1 EINVAL |
Not measured (BELIEVED): `__WALL` (0x40000000) semantics (not needed by musl 1.2.6 callers listed in section 1); whether a blocking `wait4` with only ineligible children returns ECHILD at once (expected from the WNOHANG result, not run: a bug would hang).


### 2a. Re-measurement with a musl static program (2026-11-28; ONLY W11 measured this)
Status: HOST-MEASURED by W11 alone. A reviewer's strace of a glibc program could not reproduce the exact clone flags, because glibc uses `clone3` and strace does not print its flags; the figures below come from a static program linked against the pinned musl 1.2.6 (`libc.a` and `crt1.o` of W04's build), whose `posix_spawn` and `syscall(SYS_clone, ...)` issue the plain `clone` syscall, so strace prints the flags. Command shape: `strace -f -e trace=clone,wait4,execve,exit_group`, `ulimit -c 0`, `prctl(PR_SET_DUMPABLE, 0)` in the program, no core dump produced (`coredumpctl` shows none). A first run of this program was discarded: an unreaped zombie from the `__WCLONE`-on-SIGCHLD-child probe answered the later `wait4(-1, WNOHANG)`; the zombie is now reaped first. Host kernel Linux 7.2.15 x86_64.

Raw `clone` with only an exit signal, then `wait4` (strace, trimmed to the syscall text; pids dropped):
```
clone(child_stack=NULL, flags=SIGCHLD) = N            wait4(N, ..., 0, NULL) = N              status 0x500
clone(child_stack=NULL, flags=0) = N                  wait4(N, ..., 0, NULL) = -1 ECHILD ; wait4(N, ..., __WCLONE, NULL) = N
clone(child_stack=NULL, flags=SIGUSR1) = N            wait4(N, ..., 0, NULL) = -1 ECHILD ; wait4(N, ..., __WCLONE, NULL) = N
clone(child_stack=NULL, flags=SIGRT_32) = N           (exit signal 64) wait4 0 = -1 ECHILD ; __WCLONE = N
clone(child_stack=NULL, flags=65) = -1 EINVAL
clone(child_stack=NULL, flags=SIGCHLD) = N            wait4(N, ..., __WCLONE, NULL) = -1 ECHILD ; then plain wait4(-1, ..., 0, NULL) = N
clone(child_stack=NULL, flags=0) = N   (child live)   wait4(N, WNOHANG) = -1 ECHILD ; wait4(N, WNOHANG|__WCLONE) = 0 ;
                                                      wait4(-1, WNOHANG) = -1 ECHILD ; wait4(N, __WCLONE) blocks, returns N after the child's exit_group(0)
```
`posix_spawn` (musl):
```
clone(child_stack=0x7fff..., flags=CLONE_VM|CLONE_VFORK|SIGCHLD <unfinished ...>
[child] execve(...) <unfinished ...>
<... clone resumed>) = C                       (the parent's clone returns after the child's execve)
--- missing path ---
clone(child_stack=0x7fff..., flags=CLONE_VM|CLONE_VFORK|SIGCHLD <unfinished ...>
[child] execve(...) = -1 ENOENT (No such file or directory)
[child] exit_group(127) = ?
<... clone resumed>) = C                       (the parent resumes only after the child's exit_group(127))
wait4(C, ..., 0, NULL) = C                     (issued by musl itself; posix_spawn returns ENOENT; a later waitpid(C) by the caller = -1 ECHILD)
```
Result: every claim in the table above that concerns exit signals, `__WCLONE` eligibility, exit signal 65, the live-child WNOHANG behaviour (now with the polluting zombie removed), the 0x4111 flags of `posix_spawn` and the failed-exec behaviour is reproduced. The blocking-`wait4`-with-only-ineligible-children case is still NOT measured. One refinement of the table: musl's own `posix_spawn` reaps the child even on a failed exec, so the caller must not `waitpid` it again.

## 3. Semantics to implement (DECISION, each backed by section 2)
1. clone flags: accept VM, FILES (today) plus VFORK, and an exit-signal byte in 0..64 for non-thread clones (65.. is EINVAL; THREAD still needs byte 0, a thread-work item); VFORK without VM is accepted (measured). Everything else stays EINVAL (strict, as before; SIGHAND without VM stays EINVAL, as measured).
2. Exit signal: store it in the child (`exit_signal`, default SIGCHLD for fork/vfork/fork-style clone, 0 = none). At exit the parent group gets that signal instead of SIGCHLD; 0 means no signal. The existing order stays: ZOMBIE, wake parent, then the signal.
3. wait4 option `__WCLONE` (0x80000000): a child is eligible iff `(c->exit_signal != SIGCHLD) == ((options & __WCLONE) != 0)`. With neither `__WCLONE` nor `__WALL`, children with exit signal SIGCHLD only. A pid or -1/0/-pgrp request with no eligible child is -ECHILD. `__WALL`/`__WNOTHREAD` stay -EINVAL (not needed).
4. CLONE_VFORK: the parent is suspended until the child (a) completes a successful execve (after the point of no return, when its old mm reference is dropped) or (b) exits (any path: exit, fatal signal, exit_group). A FAILED exec does NOT release the parent (measured); the child's exit does. The suspension is a per-child completion flag (`vfork_done`) plus a wait on the parent's existing `wq` with the condition "child.vfork_done", FATAL-only (`AX_WAITF_FATAL`: only SIGKILL ends it, per the W09 API), run in the clone adapter after `proc_clone_ex` returns, WITHOUT `proc_lock` held. The wait condition is tested FIRST, so a child that releases before the parent starts waiting (the child is started under `proc_lock`) is not a lost wake. Releasing a parent: set the flag under `proc_lock`, then `ops->wake_parent`.
5. CLONE_VM shares the address space (`c->mm = parent->mm; refs++`, as today). `execve` in such a child loads into a NEW address space and drops its reference; the parent keeps its mm. Exit of a child that shares an mm only drops a reference.
6. The new child starts with rax = 0 and rsp = the `stack` argument when it is nonzero (CURRENT[sig1f]: `ops->thread_new(c, parent, f, child_stack)`), so musl's `__clone` stub (`src/thread/x86_64/clone.s:5-28`, CURRENT[musl]) can pop `arg` and call `func`.
7. No threads, no futex, no SIGHAND needed: SIGCHLD-style spawn only. The signal handler table is still copied (no SIGHAND); pending signals are cleared in the child (as today for fork).

## 4. Test list (host first, each with a negative control; none written or run yet)
Host fakes (the `kernel/proc/tests` pattern on sig1f):
1. posix_spawn-like sequence: `clone(VM|VFORK|SIGCHLD)` -> child `execve` success -> the parent's wait completes; the parent did not return before the exec (order recorded with a trace array). Negative control: a mutant that never sets `vfork_done` must make this test FAIL (the suite checks that the parent is still blocked).
2. child exits without exec -> parent released at exit; status and SIGCHLD correct.
3. FAILED exec (ops->exec returns an error) -> parent NOT released; child `exit(127)` releases it. Negative control: a mutant that releases on the failed exec must fail the test.
4. Release before the parent waits (child runs and execs first): no lost wake, no hang.
5. SIGKILL to the blocked parent interrupts the vfork wait; SIGTERM/SIGSTOP/SIGUSR1 do not (FATAL-only); refs and mm balance (leak check with the alloc counter).
6. Shared mm accounting: after the child's exec the parent's mm refs == 1, the child's old reference dropped; after the child's exit-without-exec the mm refs == 1.
7. Exit-signal matrix: 17, 0, 10, 64 deliver the right signal (or none) to the parent; 65 is -EINVAL; negative control: delivering SIGCHLD for a 0 child must fail the test.
8. wait4 eligibility matrix exactly as measured: exit signal 17 vs {0, no __WCLONE}, {0, __WCLONE}, {17, __WCLONE} (ECHILD), a LIVE ineligible child with WNOHANG (ECHILD), `wait4(-1)` mixes, and no zombie left behind; negative control: a mutant that ignores `__WCLONE` must fail.
9. Flag validation unchanged for everything not listed (unknown bits, SIGHAND without VM, THREAD) and fault injection at each allocation of the clone path (no leak, no half-linked child).
Real scheduler (W08/W09, `test_proc_sched_real.c` pattern): the vfork wait and release with real wait queues, the interrupt by a fatal signal, and the order ZOMBIE -> wake -> signal.
Host oracle: the probe programs of section 2 are re-run under the same expectations as a table (spawn, failed spawn, `system`, wait semantics); the expected output is the section 2 table. QEMU evidence (musl `posix_spawn`, `system`, `popen`, `faccessat` fallback in a ring-3 test) only after the user-return path (W12 `ax_user_regs`) and exec work; labelled NOT TESTED until then.

## 5. Risks and open points
- exec in a VM-sharing child must not free or modify the parent's address space (the loader builds a new one; the failure contract "nothing mapped into the OLD space" holds): needs the exec_load caller in proc to drop the child's mm reference exactly once.
- The parent may be killed while the child still runs on the parent's stack memory (musl's `char stack[1024+PATH_MAX]`, `posix_spawn.c:175`): safe only because the mm is reference-counted.
- A stopped group: a VFORK parent ignores stop signals until released (FATAL-only wait); acceptable, matches the measured "parent suspended".
- `wait4(-1)` blocking with only ineligible children is ECHILD (BELIEVED, section 2): a wrong guess hangs; the host oracle must cover it with a timeout before the code lands.
- Interplay with the thread work (T044): CLONE_VFORK|CLONE_THREAD is not allowed; the group-exit rules there must call the same release path.

## 6. Scope and order
Small, independent of threads/futex/SIGHAND: (a) wait4 `__WCLONE` plus `exit_signal` field, (b) flag acceptance, (c) the vfork completion, (d) tests as above. Owner L05 (T045, P1 per Archie). No code until the notes are merged.

## 7. Interim: vfork is a copy (CURRENT[main])
`ax_do_vfork` (`kernel/syscall/handlers.c:265-268`; its own comment at `:262-264` says "vfork == fork today") forwards to the fork op; the host test `vfork_calls_fork_op_with_frame` (`tests/host/syscall/syscall_test.c:505-506`) pins that, and the status-table row for syscall 58 says the same. The child therefore gets a COPY of the address space and the parent is NOT suspended. This is a conscious interim: it is safe for a program whose vfork child only calls an `exec*` or `_exit`, which is the pattern of dash's `vforkexec`. It breaks a program that relies on real shared-memory vfork semantics, in two ways: (a) the child writes a variable that the parent reads after the child's exec/exit (the write lands in the copy); (b) the parent must not run until the child has exec'd or exited (the parent keeps running immediately).

Tests that would catch it (FOR A FUTURE TEST, NOT RUN; nothing here was executed): (1) a ring-3/QEMU test: the vfork child sets a global and then execs; the parent must see the new value, and must not have run before the exec; (2) a host-fake test on the proc adapter once vfork maps to `clone(VM|VFORK)`, asserting that the parent is suspended until the child's exec or exit and that the address space is shared. `vfork_calls_fork_op_with_frame` must change together with the mapping, or it fails (which is the intended tripwire). Status: NOT TESTED beyond the existing host test of the current forwarding.
