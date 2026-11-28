# L05-W09 STATE

- Task: T008 preemption and sleep (kernel/sched/preempt.c, waitq.c, preempt_selftest.c, include/ax/preempt.h)
- HOST-TESTED: tests/host/sched/run-preempt.sh (32/32)
- QEMU-TESTED (KVM, q35, OVMF, x2APIC): tests/qemu/preempt.sh -> preempt 16/16 rc 33; `nohook` negative control fails by watchdog rc 35. no-end-marker runner path NOT exercised
- Not covered: ring-3 frames, xAPIC (needs ax_mmio_map), TCG, arch_init path (does not boot clean), SMP
- Bring-up in the test is LAPIC-only (no ACPI), isr.S assembled by the script because kernel/Makefile.inc only builds .c
- Reports to L05 only
