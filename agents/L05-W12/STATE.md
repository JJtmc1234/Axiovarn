# L05-W12 STATE

- Worker: L05-W12 (lead L05). Branch for merge: agent/L05-W12-merge (own files only, on main). Older working branch: agent/L05-W12-clean.
- Task: T008 user-mode entry on x86-64
- Done, QEMU-TESTED via tests/qemu/usermode.sh [--negative|--negative-fork]: ring 3 entry (ax_enter_user), SYSCALL/SYSRET stub with rev 3 frame (rbx..r15), ax_enter_user_frame for fork children, fault-fixup table + fault-safe copy_from/to_user, FS base set/get
- The QEMU test needs W10 kernel/include/ax/syscall_dispatch.h (not on main yet; syscall.h and abi_types.h are on main). Last run overlaid it, uncommitted, from agent/L05-W10-merge d7d5c25. The overlay disappears once W10 is merged (usermode merges after W10).
- HOST-TESTED: tests/host/usermode/run.sh (test_fixup.c 9 checks, test_usermode_stack.c 26 checks), exit 0 / 77 skip
- NOT TESTED: real fork from W11's scheduler, iretq path of ax_enter_user_frame, ELF loader -> ring 3, real L04 #PF handler wiring (selftest uses its own test IDT), per-thread FS save/restore, swapgs on ring-3 interrupts
- Rootfs builder retired (W06 owns it)
