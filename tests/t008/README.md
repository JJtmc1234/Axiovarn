<!-- SPDX-License-Identifier: MIT -->
# T008 tests (L05-W14)

Run: `make -C tests/t008/host check` (override ROOT_SCHED / ROOT_SYSCALL / ROOT_PROC / ROOT_EXEC to test other
branches' sources; scratch trees go under a private `mktemp -d -p ~/.cache/axiovarn`, never /tmp). All HOST-TESTED, nothing QEMU-tested.

| Suite | Target code | Cases | Notes |
|---|---|---|---|
| sched | W08 sched.c + switch.c (real ctx-switch asm on host) | 28 | 3/3 mutations caught |
| syscall | W10 dispatch.c, ABI numbers vs host Linux __NR_* | 29 | |
| elf_adv | W13 elf.c (4f36d54) | 111 | independent oracle on every accept, seeded fuzz (cap 5M iters, in memory), ASan+UBSan; 24/24 mutations caught |
| dispatch_adv | W10 dispatch/usercopy/handlers: ENOSYS policy, 64-bit nr aliasing, native 4096 args, writev | 57 | ASan+UBSan; 15/16 mutations caught + the survivor now covered |
| procinfo_adv | W10 + W11 ax_procinfo end to end (record size, cursor, zombies, short buffers, EFAULT, leaks) | 44 pass, 1 SKIP | run twice: sanitized and plain -O0 (plain catches uninitialised-stack leaks); 12/16 mutations caught, rest equivalent (defence in depth) |
| QEMU forms (elf_adv, dispatch_adv) | same sources built with -DAX_QEMU into the kernel via --wrap=kmain; `tests/t008/qemu/run.sh KROOT EXEC_ROOT [SYS_ROOT]` | 111 + 57 | QEMU-TESTED (kernel mode, KVM, fake user memory; no ring 3): exit 33, 168 PASS lines, negative controls give exit 35. Hosted on W08's boot tree (agent/L05-W08-merge b50e9c5) |
| ring 3 / real user pointers | | | NOT TESTED (W10 has its own ring-3 selftest) |

Known SKIP: `procinfo_adv.efault_partially_mapped_buffer_nothing_written` is a real spec/implementation gap, see agents/L05-W14/HANDOFF.md.

## Which trees each host target needs (override with ROOT_* on the make command line)
Verified set (W15's refs, all six targets build and pass): ROOT_SCHED = agent/L05-W08-merge 591d772, ROOT_SYSCALL = W10 merge rev8
14fefa2, W15 also verified 7014532b (30169bb is too old: no AX_F_* / AX_ID_*), ROOT_PROC = W11 2a139a8 (also builds and passes with 31a678b), ROOT_EXEC = agent/L05-W13-merge ab9ddeb (replaces c0c6b1b).

| Target | Needs | Notes |
|---|---|---|
| test_sched | ROOT_SCHED: kernel/sched/{sched,switch}.c, kernel/include/ax/{sched,alloc}.h | |
| test_syscall | ROOT_SYSCALL: kernel/syscall/dispatch.c, kernel/include/ax/syscall*.h | |
| test_elf_adv | ROOT_EXEC: kernel/exec/elf.c, kernel/include/ax/elf.h | needs the 4f36d54 contract or later |
| test_dispatch_adv | ROOT_SYSCALL (+ ROOT_PROC headers for abi_types.h if ROOT_SYSCALL lacks them) | |
| test_procinfo_adv, _plain | ROOT_SYSCALL + ROOT_PROC: proc.c proc_path.c proc_syscall.c proc_info.c tests/fake_normalize.c and W11's tests/include stub headers | links `stub_fs.c`: T008-owned, weak fakes for the L07 vfs/cred calls (ax_fdtable_*, ax_fd_*, ax_dentry_*, ax_cred_*). If a tree's own test support defines the same symbols, theirs win. A future proc tip that needs more L07 symbols will fail to link: add the fake to stub_fs.c, do not drop the target |
Scratch trees: `mktemp -d -p ~/.cache/axiovarn`, never /tmp.

## What the procinfo targets prove, and what they do not
`stub_fs.c` fakes (ax_cred_init_root, ax_cred_has_cap, ax_fdtable_set_owner, ax_fd_get_cloexec, ax_fd_get_flags,
ax_fd_set_flags and the other fdtable/dentry calls) exist ONLY so the process layer links on the host. W15 confirmed it:
changing ax_cred_init_root to return a non-root credential and ax_cred_has_cap to always return 0 still gives 44/0.
So test_procinfo_adv and test_procinfo_adv_plain do NOT test any credential or permission logic and do NOT test any
fd-flag or close-on-exec behaviour. They test: ax_procinfo record layout and size, cursor paging and ordering, zombie
listing, short and faulting buffers, flags/range checks, uninitialised-stack leaks, and process-table behaviour
(clone, exit, wait4, reparenting) at the level procinfo observes it. ax_procinfo shows all processes to all callers
(ABI draft), so there is no restricted view to assert on; a credential-dependent assertion would need a feature that
does not exist yet.
