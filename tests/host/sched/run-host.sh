#!/bin/sh
# Host test for kernel/sched. Usage: sh tests/host/sched/run-host.sh  (from repo root)
set -e
out=${BUILD:-build}/sched-host; mkdir -p "$out"
cc -std=gnu11 -Wall -Wextra -Werror -O1 -g -DAX_HOST_TEST -Ikernel/include -Itests/host/sched/stub-include \
   kernel/sched/sched.c kernel/sched/switch.c tests/host/sched/alloc_stub.c \
   tests/host/sched/test_sched.c -o "$out/test_sched" -fno-pie -no-pie
echo "AXV-TEST BEGIN sched"
"$out/test_sched"
