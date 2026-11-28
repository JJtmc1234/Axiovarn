# T001 plan: Limine boot of a minimal x86-64 kernel, serial output (0.0.1)

Owner: L06 (won draw 1, docs/DECISIONS.md). Done means: `scripts/mkiso.sh` builds an ISO, `scripts/run-qemu.sh` boots it in QEMU/OVMF (KVM when available), and the serial log shows the banner line `Axiovarn kernel booted`. Everything runs in QEMU. No physical disks are touched. Never fake a result: a smoke test passes only when the real serial output contains the banner.

## Layout (L06 decides it for T001; L02 owns the top-level Makefile and will include `kernel/Makefile.inc`)
```
boot/limine.conf
kernel/Makefile.inc                  W01
kernel/arch/x86_64/linker.ld         W01
kernel/arch/x86_64/boot.c            W02  (_start, Limine requests)
kernel/arch/x86_64/serial.c          W05  (16550 COM1)
kernel/core/main.c                   W06  (kmain)
kernel/core/printk.c                 W06
kernel/core/panic.c                  W06
kernel/include/ax/limine.h           W02  (protocol header)
kernel/include/ax/serial.h           W05
kernel/include/ax/log.h              W06  (log hook, shared with L07)
kernel/include/ax/alloc.h            W06  (stub declarations only, shared with L07)
kernel/include/ax/types.h            W06
scripts/build-kernel.sh              W01  (build/kernel.elf)
scripts/mkiso.sh                     W03  (build/axiovarn.iso)
scripts/run-qemu.sh                  W04
tests/boot/smoke.sh                  W07
docs/boot.md                         W11
```
Each worker owns only its files. Need a change in someone else's file: message that worker or the owner's sibling, not Archie.

## Toolchain
clang `--target=x86_64-unknown-none-elf`, ld.lld, freestanding, `-mno-red-zone -mno-sse -mno-mmx -mcmodel=kernel`, higher-half link at 0xffffffff80000000. CC, LD, CFLAGS are overridable variables. Limine from /usr/bin/limine and /usr/share/limine. OVMF at /usr/share/edk2/x64/OVMF_CODE.4m.fd (copy VARS to a temp file, never modify the system copy).

## Assignments
- W01 build: linker.ld, scripts/build-kernel.sh, kernel/Makefile.inc. Produces build/kernel.elf from kernel/**/*.c.
- W02 boot: Limine protocol header (vendor with its license text, or write from the spec), base revision, request markers, `_start`, stack, call kmain(). Check license before vendoring.
- W03 image: boot/limine.conf and scripts/mkiso.sh, hybrid BIOS+UEFI ISO with xorriso and Limine. Writes only under build/.
- W04 runner: scripts/run-qemu.sh. KVM if /dev/kvm usable else TCG, OVMF pflash, `-serial stdio` or file, `-display none` option, isa-debug-exit, optional `-s -S`. No physical disks in any -drive.
- W05 serial: 16550 COM1 init, putc/puts, no interrupts.
- W06 core: kmain prints the banner via the serial driver, printk with %s %d %u %x %p, panic() that prints and halts, headers log.h/alloc.h/types.h (alloc.h declares ax_alloc/ax_free only; L07 stubs against it).
- W07 smoke test: tests/boot/smoke.sh boots the ISO headless with a timeout, captures serial to a log, passes only if the banner is in it, exit codes 0/1/2 (pass/fail/timeout). Align with L08's T004 harness through L06.
- W08 reviews W01 and W02. W09 reviews W03 and W04. W10 reviews W05 and W06. Reviewers run the code, report findings to L06 in writing, and do not edit other workers' files.
- W11 docs/boot.md: how to build, run, debug, expected output, honest list of what was and was not tested.
- W12 to W15 standby for follow-ups (memmap and HHDM print, framebuffer text, UEFI vs BIOS matrix test, CI-style `make test` hook with L02). L06 assigns them when the base boots.

## Rules reminder
Work on branch agent/L06-Wxx in your worktree. Commit small. Keep agents/L06-Wxx/STATE.md and HANDOFF.md current. Report to L06 only. No secrets, no publishing, no hosting.

## Archie rulings (docs/DECISIONS.md)
Serial test marker format: `AXV-TEST BEGIN|PASS|FAIL|SKIP|END <suite>.<case>`. W07's smoke test emits and checks this format as well as the banner.
