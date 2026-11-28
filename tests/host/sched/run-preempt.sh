#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test for preemption/wait queues. Needs ax/sched.h; fetched from agent/L05-W08 if absent.
# Usage: sh tests/host/sched/run-preempt.sh (from repo root)
set -e
root=$(git rev-parse --show-toplevel)
cd "$root"
inc=build/host-inc
out=${BUILD:-build}/sched-host; mkdir -p "$inc/ax" "$out"
for h in "sched.h:agent/L05-W08"; do
	f=${h%%:*}; b=${h##*:}
	[ -f kernel/include/ax/$f ] || git show "$b:kernel/include/ax/$f" > "$inc/ax/$f"
done
${CC:-cc} -std=gnu11 -DAX_HOST_TEST -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
	-Ikernel/include -I"$inc" \
	kernel/sched/preempt.c kernel/sched/waitq.c tests/host/sched/test_preempt.c \
	-o "$out/test_preempt"
./"$out/test_preempt"
