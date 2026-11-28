# SPDX-License-Identifier: GPL-3.0-only
# kernel/sched/Makefile.inc - scheduler unit (T008). Owner: L05-W08 (preempt/waitq: W09).
# Append-only (+=), never sets the default goal (L02 rule). No compile rules: the kernel
# build (kernel/Makefile.inc, L06) globs kernel/**/*.c itself, so this only lists the unit.
#
# Host tests live in tests/host/sched/ (not under kernel/), so the glob never sees them.
SCHED_SRCS += kernel/sched/sched.c kernel/sched/switch.c
# Preemption, wait queues, sleep (L05-W09). They need L04's timer (ax_ticks, ax_timer_hz,
# ax_timer_set_tick_hook, kernel/arch/x86_64/time.c). Until that is in the tree they are
# kept out of the kernel build so it still links; this switches on by itself.
SCHED_SRCS += kernel/sched/preempt.c kernel/sched/waitq.c
ifeq ($(wildcard kernel/arch/x86_64/time.c),)
KSRC_EXCLUDE += kernel/sched/preempt.c kernel/sched/waitq.c kernel/sched/preempt_selftest.c
endif
# axfs/wait.h binder (L05-W09): needs L07's header (kernel/fs/include/axfs/wait.h) and the wait queues above.
# Self-enables when the header is in the tree; the include path is added for this one object only.
SCHED_SRCS += kernel/sched/wait_bind.c
ifeq ($(wildcard kernel/fs/include/axfs/wait.h),)
KSRC_EXCLUDE += kernel/sched/wait_bind.c
else
# `override`: a CFLAGS given on the make command line (e.g. tests/qemu/preempt.sh, CI) would otherwise replace this
# target-specific += and the build would fail with "axfs/wait.h not found".
$(or $(BUILD),build)/kobj/sched/wait_bind.o: override CFLAGS += -I$(or $(KERNEL_DIR),kernel)/fs/include
endif
ifeq ($(wildcard kernel/arch/x86_64/time.c),)
KSRC_EXCLUDE += kernel/sched/wait_bind.c
endif
# Not part of the kernel image unless a boot test wants it:
SCHED_SELFTEST_SRCS += kernel/sched/sched_selftest.c
# Host tests: sh tests/host/sched/run-host.sh ; sh tests/host/sched/run-preempt.sh (also runs test_waitq_real and test_wait_bind) ; sh tests/host/sched/check-no-test-defines.sh
# QEMU: tests/qemu/preempt.sh [nohook] (needs L04 timer), tests/qemu/preempt-user.sh [nohook|corrupt|nogate] (ring-3 user-return hook, KVM -cpu host), tests/qemu/sched.sh (needs only L06 boot), tests/qemu/sched-user.sh (needs W12/W10/L04 merged)
