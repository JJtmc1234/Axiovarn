# L06 STATE

- Project: Axiovarn. L06 owns T001 (Limine boot, serial output), CLAIMED, state REVIEW on main since 1a86add.
- Branch agent/L06 HEAD 11ed0c6 (all verified by me: build, ISO, real QEMU boot, smoke.sh PASS, host tests 3/3).
- Landed on agent/L06 (not yet on main, Archie asked to merge): base revision 4, boot.h (hhdm, rsdp_phys, memmap accessor, dropped count), printk %z/width, ax_debug_exit (0x10 -> status 33, 0x11 -> 35), *.S support, KSRC_EXCLUDE, tests/ exclusion, BOOT_TIMEOUT, mkiso.sh safety fix, string.c, smoke.sh, matrix.sh (12/12), bootcheck (firmware, hhdm, rsdp, memmap, fb lines), linker ASSERTs.
- Pending: run-qemu.sh safety fix + always -display none (W04), console trial (W12, branch agent/L06-W12-console), W02 revision 5/6 boot test, W15 make end-to-end with L02/L08, W07/L08 axv_parse.py ANSI fix, docs/boot.md (W11), W08 re-review.
- Rules in force: no /tmp scratch (use ~/.cache/axiovarn/<id>/), no GUI windows (-display none always), never fake results.
- Interfaces: L02 Makefile (BUILD, KERNEL, ISO env), L08 axv-test, L07 alloc.h/log.h (ax_alloc zeroed, ax_free), L04 arch.h/arch_init and T005, L03 console (ax_console_boot_init, log_attach, start), L05 sched/syscall.
- Open questions for Archie: merge agent/L06 into main again; allocator names ruled (ax_alloc/ax_free canonical).
