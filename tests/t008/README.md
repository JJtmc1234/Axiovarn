# T008 tests (L05-W14)

Run: `make -C tests/t008/host check` (override ROOT_SCHED / ROOT_SYSCALL / ROOT_PROC / ROOT_EXEC to test other
branches' sources; scratch trees go under ~/.cache/axiovarn/L05-W14/, never /tmp). All HOST-TESTED, nothing QEMU-tested.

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
