# kernel/sched/Makefile.inc - scheduler unit (T008). Owner: L05-W08 (preempt/waitq: W09).
# Append-only (+=), never sets the default goal (L02 rule). No compile rules: the kernel
# build (kernel/Makefile.inc, L06) globs kernel/**/*.c itself, so this only lists the unit.
#
# Host tests live in tests/host/sched/ (not under kernel/), so the glob never sees them.
SCHED_SRCS += kernel/sched/sched.c kernel/sched/switch.c
# preempt.c and waitq.c (L05-W09) append themselves when they merge; they need L04 time.h.
# Not part of the kernel image unless a boot test wants it:
SCHED_SELFTEST_SRCS += kernel/sched/sched_selftest.c
# Host tests: sh tests/host/sched/run-host.sh ; sh tests/host/sched/check-no-test-defines.sh
# QEMU: tests/qemu/sched.sh (needs only L06 boot), tests/qemu/sched-user.sh (needs W12/W10/L04 merged)
