#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test for kernel/sched. Usage: sh tests/host/sched/run-host.sh  (from repo root)
# SCHED_DEFS="-DAX_SCHED_TEST_NO_FPU_SAVE" builds a negative control (expected to FAIL fpu cases).
set -e
out=${BUILD:-build}/sched-host; mkdir -p "$out"
INC="-Ikernel/include -Itests/host/sched/stub-include"
# The scheduler is built like the kernel: no SSE/MMX codegen, so only threads own xmm state.
cc -std=gnu11 -Wall -Wextra -Werror -O1 -g -DAX_HOST_TEST $SCHED_DEFS $INC -mgeneral-regs-only -fno-pie -c \
   kernel/sched/sched.c -o "$out/sched.o"
cc -std=gnu11 -Wall -Wextra -Werror -O1 -g -DAX_HOST_TEST $INC -mgeneral-regs-only -fno-pie -c \
   kernel/sched/switch.c -o "$out/switch.o"
cc -std=gnu11 -Wall -Wextra -Werror -O1 -g -DAX_HOST_TEST $INC -fno-pie -no-pie \
   "$out/sched.o" "$out/switch.o" tests/host/sched/arch_fpu_host.c tests/host/sched/alloc_stub.c tests/host/sched/test_sched.c -o "$out/test_sched"
echo "AXV-TEST BEGIN sched"
"$out/test_sched"
