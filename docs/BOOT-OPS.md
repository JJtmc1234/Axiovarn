<!-- SPDX-License-Identifier: MIT -->
# Boot ops table of the syscall dispatcher (L05-W10)

**Status: default OFF, nothing in default boot.** The table and `ax_syscall_boot_init()` are compiled into every kernel, but nothing
calls them unless the kernel is built with `-DAX_SYSCALL_BOOT` (the one kmain call, a separate commit owned by L06). A default
build still has no installed syscall backend, and a default boot log is byte-identical to a kernel without this work.

`kernel/syscall/boot_ops.c` defines `const ax_syscall_ops_t ax_syscall_ops_boot` and `unsigned ax_syscall_boot_init(void)`
(`kernel/include/ax/syscall_boot.h`). The table is built ONLY from backends that exist in main. Every other slot stays NULL,
which the dispatcher answers with -ENOSYS (EBADF for close/dup/dup2 and for unbound fds): a missing backend is never faked.

## Who calls it, and when
- `ax_syscall_boot_init()` needs **neither the heap nor the pmm**: a static const table plus `ax_syscall_init()`. The host test
  `tests/host/syscall/run.sh` checks that `boot_ops.o` has exactly seven undefined symbols (the four arch functions,
  `ax_rng_getrandom`, `ax_syscall_init`, `serial_putc`) and that it links without any allocator.
- kmain order (Archie, via L05; L06 owns kmain): `arch_init` (mm is up inside; `ax_gdt_init()` and `ax_idt_init()` run at the top
  of `arch_init`, kernel/arch/x86_64/arch_init.c) -> `random_boot_init()` (L16; called on main at kernel/core/main.c:53, always, before the flag-gated calls) -> **`ax_syscall_boot_init()`**
  -> `ax_sched_boot_init()` / `ax_usermode_init()` (W08, later) -> `bootcheck_run()`. This table never calls `ax_usermode_init`
  and never allocates a kernel stack.
- The kmain call is a separate commit behind `AX_SYSCALL_BOOT`, default OFF. With the flag off, kmain is unchanged and the
  boot serial log is byte-identical to main. Under the flag kmain prints `syscall: boot ops installed, N slots`.
- `AX_RNG_BOOT_INIT` exists ONLY in the QEMU selftest kmain (tests/qemu/syscall-ring3/selftest.c) as a test guard for
  `random_boot_init()`; real kmain must not use it (main's kmain already calls `random_boot_init()` itself, kernel/core/main.c:53).

## Slots
| slot | boot table | backend / owner |
|---|---|---|
| arch_copy_from_user, arch_copy_to_user | **wired** | `ax_arch_copy_from/to_user`, kernel/arch/x86_64/usercopy_arch.c (W12): fault-safe (fixup), SMAP stac/clac. Same signatures as the ops, no adapter. |
| set_fs_base, get_fs_base | **wired** | `ax_arch_set/get_fs_base`, same file, `<ax/arch_user.h>`. Same signatures, no adapter. |
| random_fill | **wired** | `ax_rng_getrandom` (L16 T020, kernel/core/random.c). The RNG is UNSEEDED until `random_boot_init()` runs: flags without GRND_INSECURE give -EAGAIN, INSECURE gives best-effort bytes (NOT secure). |
| console_write | **wired, INTERIM** | polled serial loop over `serial_putc` (fd 1 and 2 while `fds_bound == 0`); **the interim `console_write` is L06/L03's to replace** (T007 console); until then it is a polled `serial_putc` loop. Optional: `-DAX_BOOT_NO_CONSOLE` leaves it NULL. |
| exit | **wired, BOOT-ONLY** | `boot_exit` in boot_ops.c (T043): prints `init: exit N` on serial, then in a test build `ax_test_shutdown(POWER_OFF, N)` (N=0 -> QEMU rc 33, else 35); in a normal build `PANIC: init exited N, halting` and `cli; hlt` (never a silent hang). Does not return. One init, no process table: **W11's `ax_proc_sys_exit` (AX_PROC_ENABLE=1) replaces it**. |
| shutdown | NULL | only the test-only `ax_test_shutdown` behind `-DAX_TEST_BUILD` exists; there is no real reboot/power-off backend in main. |
| console_read, console_winsize, ioctl | NULL | tty/console input: L07 T021, L03 T007 (not in main). |
| getpid, getppid, fork, clone, execve, wait4, fd_close, dup, dup2, set_tid_address, procinfo, fcntl, getid, umask, setuid, setgid | NULL | process model: W11 (`ax_proc_sys_*`; kernel/proc/ and `<ax/proc.h>` exist only on W11's branches, NOT in main). |
| open, openat, fstat, fstatat, lseek, getdents64, mkdir, unlink, readlinkat, fd_read, fd_write, chdir, getcwd, pipe2 | NULL | VFS: L07 (not in main). |
| brk, mmap, mprotect, munmap | NULL | mm adapter (L04: mm/aspace/pmm/map exist, but no op adapter to the dispatcher's signatures yet). |
| unknown_syscall | NULL | optional hook. |

Wiring an absent slot is a one-line change in `boot_ops.c` plus the slot in `AX_BOOT_OPS_SLOTS` (header) once its backend is
in main; the host test then fails until the expected count is updated, on purpose.

## Tests
- Host: `tests/host/syscall/boot_ops_test.c` (run by `tests/host/syscall/run.sh`): the seven slots (six without console; incl. the boot-only exit) are the real symbols; no
  other slot is non-NULL (struct scan); absent backends answer -ENOSYS/-EBADF; getrandom through THIS table reaches the real
  RNG. Mutation `BOOT_OPS_CFLAGS='-DAX_TEST_BUILD -DAX_NEG_BOOT_NO_RANDOM'` (random_fill left NULL) makes it fail.
- QEMU ring 3 (`tests/qemu/syscall-ring3/run.sh`, `EXTRA_CFLAGS=-DAX_SYSCALL_BOOT`, optionally `-DAX_RNG_BOOT_INIT`): the selftest kmain
  keeps its own PML4 and user page but installs the table with `ax_syscall_boot_init()`, so ring 3 hits the REAL boot table (arch
  copy, console_write over serial, random_fill = ax_rng_getrandom). Test builds (`-DAX_TEST_BUILD`) add the test-only `shutdown`
  slot (8 slots instead of 7) so the guest can end the QEMU run through reboot(2) or exit_group(N) (`--boot-exit-group`, rc 33 for 0, `--negative-boot-exit-group` exit_group(7), rc 35); a normal kernel has no shutdown slot. The guest
  checks: getrandom(INSECURE)=16 non-zero (NOT secure bytes when unseeded), RANDOM|INSECURE=-EINVAL, NONBLOCK = 16 (seeded) or
  -EAGAIN (unseeded; printed which), getpid=-ENOSYS (no proc backend), write(7)=-EBADF, console write works; it prints
  `AXV-TEST PASS syscall.boot_ops_ring3`, rc 33. Negative control `-DAX_NEG_BOOT_NO_RANDOM` (random_fill left NULL, 6 slots):
  getrandom is -ENOSYS, rc 35. The real kmain proof stops at `syscall: boot ops installed, N slots` (flag on).

## Next backends: what a ring 3 init needs beyond write + exit_group
Status on main 0e3085ad (the boot-only exit is in main). "NULL" = the op slot is empty in the boot table, so the dispatcher answers -ENOSYS (or -EBADF for fds). Owners are those named in the slot table above; nothing here is wired by this note.

| init wants | dispatcher side | backend slot | owner / state |
|---|---|---|---|
| write(1/2), exit_group | done | console_write, exit (boot-only) | wired (this file) |
| getrandom, arch_prctl(SET_FS) | done | random_fill, set_fs_base | wired |
| set_tid_address, getpid, getppid | done | set_tid_address, getpid, getppid | W11 `ax_proc_sys_*`: on W11's branch agent/L05-W11-sig1f (gated `AX_PROC_ENABLE` there), NOT in main |
| brk, mmap, munmap, mprotect | done (mmap hint policy, range checks) | brk, mmap, munmap, mprotect | L04 mm adapter: not written |
| read(0), open("/dev/console"), close, dup/dup2 | done | fd_read/fd_write/open/fd_close/dup; console_read | L07 VFS (+ L03/L07 tty T021 for console_read); close/dup also in W11's adapter (branch only, NOT in main) |
| fork/clone/vfork, wait4, execve | done (forward the frame) | fork, clone, wait4, execve | W11 proc adapter: on W11's branch agent/L05-W11-sig1f, NOT in main; execve also W13 loader `ax_exec_op_load` and L04 address spaces; clone flags: on W11's branch agent/L05-W11-sig1f only VM|FILES are accepted, NOT in main |
| signals, pgid, kill | done (staged copies) | rt_sigaction, rt_sigprocmask, kill, tgkill, setpgid... | W11, on W11's branch agent/L05-W11-sig1f, NOT in main; NULL in the boot table |
| sockets (socket, socketpair, sendmsg...) | not started | grouped `ops->sock` (proposal) | L10 T033, gate `AX_NET_ENABLE` (planned) |
| poll, select | no handler in main (`git grep -nE 'poll|select' kernel/syscall` finds only comments in boot_ops.c:17,60; no `ax_do_poll`/`ax_do_select`), so a call gets -ENOSYS | none | unowned |

Smallest next step for a useful init: getpid/brk/mmap are the first ENOSYS an ordinary libc start-up hits; set_tid_address and arch_prctl are already fine. Real `exit`/`wait4` would come with W11's adapter (not in main), which replaces the boot-only exit slot.
