# L05-W01 STATE
- T010 W01 ABI owner. Merge-ready branch agent/L05-W01-merge (on main 60231c9): syscall.h, abi_types.h, docs/SYSCALL-ABI.md, userspace/tests/abi-check/. HOST-TESTED only; NOT QEMU-TESTED (headers only, no kernel code).
- Draft/unconfirmed: native ax_procinfo (4096).
- merge2: rt_sigsuspend (130) and setrlimit (160) added for interactive dash.
- merge3: remaining AX_O_* flags and AX_SEEK_* added (based on merge2).
- merge4: tty ioctls, termios flags, signals, ax_sigaction (stacked on merge3 e186f50).
- merge5: kernel-internal ERESTART* codes in errno_internal.h (stacked on merge4 dd8b604).
- merge6: mount/umount flags, ST_*, ax_statfs (stacked on merge5 afe266b).
- merge7: FAT attr and FS_IOC flag ioctls (stacked on merge6).
- Scratch: ~/.cache/axiovarn/ only.
