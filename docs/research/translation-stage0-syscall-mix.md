<!-- SPDX-License-Identifier: MIT -->
# Translation stage 0: syscall mix of AArch64 static musl guests

Author: L15-W06, 2026-11-28. Branch `agent/L15-W06-tr-stage0`, from main 9ce735a4. Stage 0 of `docs/research/translation-axiovarn-design.md` (section 4, on branch `agent/L15-W06`, not yet on main): host-only measurement.
Labels: **[tested]** I ran it on Mother (x86-64 Linux 7.2.15, qemu-user 11.1.2, clang 23 / ld.lld); **[sourced]** read from a file named here; **[inferred]** my reasoning.
Nothing here was run on Axiovarn. Mother is a shared multi-user box (48 logical CPUs), so timings are noisy.

## 1. How the guests were built

No AArch64 musl toolchain or sysroot exists on Mother (searched `~/.cache`, `~/ISOs`, `/usr`, `/opt`; no `aarch64-linux-musl-*`, no AArch64 `libc.a`) **[tested]**. I therefore built **musl 1.2.6 for AArch64 from a source tarball that was already on disk** (`~/.cache/axiovarn/L05-W04/musl-1.2.6.tar.gz`, sha256 `d585fd3b613c66151fc3249e8ed44f77020cb5e6c1e635a616d3f9f82460512a`; I did not compare it with upstream's published hash, nothing was downloaded) with clang as cross compiler:

```
CC="clang --target=aarch64-linux-musl" AR=llvm-ar RANLIB=llvm-ranlib LIBCC=" " \
  ./configure --target=aarch64 --prefix=$S --disable-shared && make -j16 && make install
clang --target=aarch64-linux-musl -fuse-ld=lld -static -nostdinc -isystem $S/include -nostdlib -O2 \
  $S/lib/crt1.o $S/lib/crti.o PROG.c rtstub.c $S/lib/libc.a $S/lib/crtn.o -o PROG
```

There is no compiler-rt for AArch64 here, so linking printf's float path failed on 11 soft-float helpers (`__addtf3`, `__eqtf2`, ...). `rtstub.c` defines them as `__builtin_trap()`; they are link-only and the guests print integers only **[tested: the guests ran correctly; inferred: the stubs are never reached]**. So these are real musl startup/libc paths, not hand-written syscall wrappers.

Guests (all static AArch64 ELF, run under `qemu-aarch64`):
- `hello`: `write(1,"hello\n",6)`, return 0.
- `tool`: wc-like. `open`, `fstat`, `malloc(1 MiB)`, `read` loop, `close`, anonymous `mmap`/`munmap`, `printf`. Output verified equal to host `wc` on `seq 1 200000` and `seq 1 5000000` **[tested]**.
- `thr`: 4 pthreads each doing 10000 mutex-protected increments, then join. Printed 40000, rc 0 **[tested]**.

Scratch outputs were under `~/.cache/axiovarn/L15-W06/s0` (deleted after this note).

## 2. Syscall mix (AArch64 numbering)

Command: `qemu-aarch64 -strace ./PROG > out 2> PROG.strace`; calls counted with `grep`-style regex on the strace text **[tested]**. Numbers come from `/usr/include/asm-generic/unistd.h`, the generic table AArch64 uses (`__NR3264_*` for `fstat`, `mmap`) **[sourced]**. Per-run `hello` and `tool` counts are exact for these runs. `thr` counts vary run to run (futex and sigprocmask interleave; the strace lines of different threads overlap), so treat them as one sample, not a constant **[tested: one run]**.

Last column compares by name with `docs/SYSCALL-KERNEL.md` section 26 (generated from tree state df5aa436; the handler list in `kernel/syscall/handlers.c` has 60 `REG` lines on main 9ce735a4) **[sourced]**.

| AArch64 nr | syscall | hello | tool | thr | Axiovarn today (matched by name) |
|---|---|---|---|---|---|
| 29 | ioctl | - | 1 | 1 | handler; backend: console_winsize: not in main (console (L06/L07)); console_write: not i |
| 56 | openat | - | 1 | - | handler; backend: open: not in main (L07 vfs); openat: not in main (L07 vfs) |
| 57 | close | - | 1 | - | handler; backend: fd_close: not in main (W11 adapter ax_proc_sys_*) |
| 63 | read | - | 3 | - | handler; backend: console_read: not in main (console (L06/L07)); fd_read: not in main (L |
| 64 | write | 1 | - | - | handler; backend: console_write: not in main (console (L06/L07)); fd_write: not in main  |
| 66 | writev | - | 1 | 1 | handler; backend: console_write: not in main (console (L06/L07)); fd_write: not in main  |
| 80 | fstat | - | 1 | - | handler; backend: fstat: not in main (L07 vfs) |
| 93 | exit | - | - | 4 | handler; backend: exit: not in main (W11 adapter ax_proc_sys_*) |
| 94 | exit_group | 1 | 1 | 1 | handler; backend: exit: not in main (W11 adapter ax_proc_sys_*) |
| 96 | set_tid_address | 1 | 1 | 1 | handler; backend: set_tid_address: not in main (W11 adapter ax_proc_sys_*) |
| 98 | futex | - | - | 9 | in subset, no handler (-ENOSYS) |
| 135 | rt_sigprocmask | - | - | 17 | handler; backend: rt_sigprocmask: not in main (W11 adapter ax_proc_sys_*) |
| 214 | brk | - | 2 | - | handler; backend: brk: not in main (mm (L04)) |
| 215 | munmap | - | 2 | 4 | handler; backend: munmap: not in main (mm (L04)) |
| 220 | clone | - | - | 4 | handler; backend: clone: not in main (W11 adapter ax_proc_sys_*) |
| 222 | mmap | - | 3 | 4 | handler; backend: mmap: not in main (mm (L04)) |
| 226 | mprotect | - | - | 4 | handler; backend: mprotect: not in main (mm (L04)) |

"handler" means a syscall handler is registered in the dispatcher. "backend: not in main" means the operation behind it (VFS, console, mm, process adapter) is not present in main, per the same table, so the call would still fail or be a stub at runtime **[sourced]**.

Total distinct syscalls over the three guests: 17 **[tested]**. Totals per guest: hello 3 calls (`set_tid_address`, `write`, `exit_group`); tool 17 calls; thr 50 lines of strace, including thread interleaving **[tested]**.

## 3. Gaps against what Axiovarn offers today

All gaps are by name; **x86-64 numbering in Axiovarn's table and AArch64 numbering here differ**, so a translator needs a number map in any case (section 2 gives the AArch64 side) **[sourced/inferred]**.
1. **`futex` has no handler** (in the 109-entry subset but returns -ENOSYS) **[sourced]**. Needed by `thr` (9 calls in one run). Blocks any pthread guest **[tested/inferred]**.
2. **Every other needed call has a handler but its backend is not in main**: VFS for `openat/close/read/write/fstat`, console for `ioctl/write/read`, mm (L04) for `brk/mmap/munmap/mprotect`, and the process adapter (W11) for `exit/exit_group/clone/set_tid_address/rt_sigprocmask` **[sourced]**. Not run on Axiovarn, so I cannot say they work.
3. **`clone` for threads**: musl 1.2.6 `src/thread/pthread_create.c` lines 243-245 build `flags = CLONE_VM|CLONE_FS|CLONE_FILES|CLONE_SIGHAND|CLONE_THREAD|CLONE_SYSVSEM|CLONE_SETTLS|CLONE_PARENT_SETTID|CLONE_CHILD_CLEARTID|CLONE_DETACHED`, mask 0x7d0f00 (SYSVSEM 0x00040000, DETACHED 0x00400000; values from `/usr/include/linux/sched.h`) **[sourced from musl source, read from the tarball I built from; correction by L10-W13/L15, which I re-checked]**. My qemu `-strace` of `thr` printed the same list but I only saw it truncated at `...CLONE_CHILD_CLEARTID|CLONE_DETACH` (my display cut the line and the scratch file is deleted), so the full line was not quoted **[tested, partial]**. An earlier version of this note omitted CLONE_DETACHED; that was my mistake. Linux ignores DETACHED, so Axiovarn's `clone` must tolerate it. Main's `kernel/include/ax/abi_types.h` has no `AX_CLONE_SYSVSEM` or `AX_CLONE_DETACHED` (L10 asked L05 to add them) **[sourced: rg over kernel/include, none found]**. By spec the thread flag set would be rejected today: docs/SYSCALL-KERNEL.md (clone row) says "MVP: only the fork/vfork subset (flags = SIGCHLD, optionally CLONE_VFORK|CLONE_VM); no threads yet", other flags -> EINVAL, "Threads arrive with T008 scheduler" **[sourced]**. I did not run it on Axiovarn.
4. **Syscalls larger AArch64 guests will use instead of x86-64 legacy calls**: none appeared in these three guests (`openat`, `fstat`, `exit` exist on both). AArch64 has no `open`, `poll`, `dup2` or `pipe`, so musl uses `openat`, `ppoll`, `dup3` and `pipe2`. `dup3` (292), `pipe2` (293) and `newfstatat` (262) have handlers in Axiovarn's table (backends not in main); **`ppoll` is not in the 109-entry subset and has no row** **[sourced: SYSCALL-KERNEL.md section 26 and the dup/pipe rows; AArch64 side inferred from the generic table, not run]**.
5. Not exercised by these three guests, so unmeasured: `rt_sigaction`, `getrandom`, `clock_gettime`, `nanosleep`, `getpid`, `uname`.

Sizing [inferred]: in these samples a musl hello needs 3 distinct syscalls, the stdio/file tool 11, and the pthread program 11 (including `futex` and `clone`); the union of all three is 17. These are small; the work is mostly backends and `futex`/`clone`, not the number of syscalls.

## 4. Timing, native vs qemu-user (the tool)

Wall clock from a Python `time.perf_counter()` loop around `subprocess.run` (stdout to /dev/null), 20 runs each, same input, median with min-max spread **[tested]**:

| Case | native | qemu-aarch64 |
|---|---|---|
| `tool` on 1.29 MB file (seq 1 200000) | 1.4 ms (1.1-1.8) | 12.2 ms (11.0-15.2) |
| `tool` on 38.9 MB file (seq 1 5000000) | 20.6 ms (17.8-24.3) | 131.1 ms (115.8-146.1) |
| `hello` (startup only) | n/a | 5.9 ms (5.4-8.3) |

Caveats **[tested/inferred]**: the "native" binary is a different build (x86-64, clang -O2, dynamic glibc, not the same musl code), so this is a rough ratio, not a clean translation overhead; the box is shared; 20 runs, no warmup control. Rough ratio about 6x on the large file; about 5.9 ms is qemu-user startup. A work-bound guest would show different overhead; I measured only this one syscall-light, loop-heavy program.

## 5. Commands for reproduction
`qemu-aarch64 -strace ./PROG` (stderr), `python3 -I time-runs.py 20 qemu-aarch64 ./tool big.txt` (my scratch script, a loop of 20 `subprocess.run` calls with `perf_counter`). The count and table script and the guest sources were scratch files, not committed; the guest programs are described in section 1 and are about 10 lines each.
