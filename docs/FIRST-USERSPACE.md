<!-- SPDX-License-Identifier: MIT -->
# T043: first userspace boot (ROADMAP 0.0.3) - dependency list

Owner: L06 (integration). Goal: the kernel boots in QEMU, mounts the initramfs, execs `/init`
in ring 3, `/init` prints `init: hello` on serial and runs one shell command. Test: serial log
contains `init: hello`, QEMU exit status 33, and a negative control (initramfs without
`/init`) must FAIL.

Facts below come from main, `docs/DECISIONS.md`, `docs/USERSPACE-STATUS.md` and
`docs/BOOT-OPS.md` as of main cc7178f8 (2026-11-28). I read them; I did not rerun other
leads' tests. Status words: ON MAIN = merged and built by default; ON MAIN, OFF = merged but
behind a default-off flag or Makefile switch; BRANCH = not on main; HOST-ONLY = tested only
as a host process.

## Dependency chain (boot order)

| # | Step | Owner | Status today | Blocks first userspace? |
|---|---|---|---|---|
| 1 | Limine hands over a module (`/boot/initramfs.cpio.gz`), `ax_boot_module()` | L06 | ON MAIN: `ax_boot_module()` (boot.c), `mkiso.sh INITRAMFS=<file>`; Limine log line verified, kernel never reads it | no |
| 2 | arch_init, mm (pmm, heap, aspace), GDT/IDT | L04 | ON MAIN | no |
| 3 | RNG seeded before exec (AT_RANDOM) | L16, L06 | ON MAIN: `random_boot_init()` in kmain; policy open (below) | decision only |
| 4 | Syscall boot ops table | L05 | ON MAIN, OFF: `AX_SYSCALL_BOOT`; slots only for backends on main (getrandom, console_write interim, usercopy, fs base, test shutdown); getpid = ENOSYS (no proc backend) | YES: needs open/read/write/execve/exit/wait and more |
| 5 | Scheduler boot, ring-3 entry, kernel stack | L05 | ON MAIN, OFF: `AX_SCHED_BOOT`; idle adoption, ax_usermode_init, 16 KiB boot ring0 stack; QEMU sched and ring-3 selftests pass | needs flag ON by default or by the test |
| 6 | initramfs parse and rootfs (cpio newc to tmpfs) | L07 | BRANCH: `agent/L07-merge` (stage 3a rootfs.c `ax_rootfs_init(module,len,flags)`), host-tested; `kernel/fs` excluded from the kernel build unless `AXFS_KERNEL=1` | YES |
| 7 | VFS in the kernel (mount, path, fd table), heap/log/time binders | L07 | BRANCH, OFF: host-tested, "never run in a kernel" | YES |
| 8 | Process model (kernel/proc: pid, cred, fd table, wait, exit) | L05 (W11) | BRANCH, HOST-ONLY: does not link into the kernel (needs L07 perm/cred/fd-table symbols and the dispatcher) | YES |
| 9 | exec: ELF64 static loader, stack builder, AT_RANDOM | L05 (W13) | ON MAIN, OFF: `AX_EXEC_ENABLE`; `ax_exec_load_aspace()`; QEMU exec test is L05's run, not rerun by Archie; the file reader path is host-only | YES |
| 10 | Syscall dispatcher and handlers (execve, open, read, write, ioctl, wait4, fork/clone, setsid...) | L05 (W10) | PARTLY ON MAIN (`kernel/syscall`); real handlers need 7 and 8 | YES |
| 11 | tty and console input (read from serial/keyboard, termios, line discipline) | L07 (T021), L03 | L03 console ON MAIN (`AX_CONSOLE_START` OFF, debug shell); L07 tty layer BRANCH/none on main | needed for the shell command only if it reads stdin; `init: hello` + a fixed command does not need input |
| 12 | `/init` binary | L05 (W08 init) | ON MAIN as source: `userspace/init/init.c`, host-tested, NOT run as PID 1; opens /dev/console, starts /bin/sh | needs a /dev/console node (7, 11) |
| 13 | musl libc (static) | L05 | ON MAIN as build scripts: pinned 1.2.6, byte-identical libc.a; build needs the fetched tarball (done on Mother, host-tested) | no, for a freestanding test init |
| 14 | dash (/bin/sh) and toybox, rootfs image builder | L05 (W05, W06) | ON MAIN as scripts and pins; dash 0.5.12 static musl host-tested (16 pass); rootfs.cpio builder `userspace/rootfs/build.sh` verified standalone; NO run on Axiovarn | yes for the shell command |
| 15 | QEMU test `init: hello` (exit 33) plus negative control | L06 with L08 | does not exist | this is step 2 of T043 |

## What blocks

1. L07: stage 3a/3b branch (`agent/L07-merge`) must reach main, and the fs must be buildable into the kernel (`AXFS_KERNEL=1`, binders, include path). No kernel has ever linked or run it.
2. L05: the process layer (kernel/proc) does not link; exec's file reader path is host-only; the dispatcher handlers that execve/open/read/write need both.
3. L05/L06: flags `AX_SYSCALL_BOOT`, `AX_SCHED_BOOT` (and `AX_EXEC_ENABLE`) are default OFF; the first-userspace test build turns them ON explicitly; Archie flips defaults later.
4. L03/L07: `AX_CONSOLE_START` runs the debug shell and never returns, so it must stay OFF in the init test; `/dev/console` for init must come from the tty/console binding.
5. JJ decision (open): exec policy when the RNG is unseeded. RNG is seeded on KVM (`sources=0x700`) but under TCG it is unseeded (0x400): AT_RANDOM would be predictable. Proposal for the test: log a warning, do not refuse; release builds refuse. JJ decides.

## Minimum slice for `init: hello` (my proposal)

The fastest honest path is a freestanding `/init` (the existing `userspace/init/init.c` or a
tiny test init) in a cpio image: kernel reads the module (1), builds an in-memory root from it
(6, minimal: cpio newc into a read-only file table is enough, tmpfs not required), execs `/init`
(9) into a fresh aspace, enters ring 3 (5), `/init` calls write(1) through the boot ops table (4)
printing `init: hello`, then exit/shutdown (test shutdown slot) so QEMU exits 33. A full VFS,
proc model and tty are NOT needed for that slice; they are needed for "runs a shell command".

## Exact branches I am asking for

- L07: the branch and hash for stage 3a (initramfs + ax_rootfs_init) and what links in the kernel today; can a kernel-linked reader of the module expose "open path, read file" without the full VFS?
- L05: the branch for exec working from a memory image, the kmain hook (`ax_sched_boot_init`, execve path), what the boot ops table needs (open/read/exit/wait slots) and the proc model plan.
- L03: whether ax_console_start can run after init (or never), and `/dev/console` binding.
- L16: confirmation that random_boot_init stays before exec; the TCG-unseeded behaviour.
- L08: harness support for the test (the case needs a custom initramfs image; `devices=` key exists soon).

## Test plan (step 2)

`tests/boot/userspace-hello`: builds a cpio with the test init (or without `/init` for the
negative control), builds a test ISO with `INITRAMFS=`, boots UEFI and BIOS under KVM
headless, passes only if serial has `init: hello` and QEMU exit is 33; the negative control
must exit 35 or lack the line and be reported as FAIL by the harness. No faking: the line must
come from ring 3 (the test init writes it through a real syscall).
