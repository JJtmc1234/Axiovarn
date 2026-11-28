#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test for preemption/wait queues (L05-W09). Builds into $AX_TMP and writes nowhere else.
# Exit: 0 pass, 77 skip (reason on the last line), anything else fail. Self-contained timeout: a hung test
# prints "FAIL preempt (timeout)" as its last line and exits 1 (HOST_TEST_TIMEOUT seconds, default 100).
cd "$(dirname "$0")/../../.." || exit 2
CC=${CC:-cc}
command -v "$CC" >/dev/null 2>&1 || { echo "$CC not installed"; exit 77; }
command -v timeout >/dev/null 2>&1 || { echo "timeout(1) not installed"; exit 77; }
# Scratch: a PRIVATE mktemp -d, inside the caller's $AX_TMP when it is set (never removed itself: it is the caller's),
# else under ~/.cache/axiovarn. Only the directory created here is removed.
parent=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$parent" || exit 2
PRIV=$(mktemp -d "$parent/preempt.XXXXXX") || exit 2
trap 'rm -rf "$PRIV"' EXIT INT TERM
AX_TMP=$PRIV
export TMPDIR="$AX_TMP"   # compiler temporaries (cc1/as/ld) go here too, never to /tmp (RAM-backed tmpfs)
"$CC" -std=gnu11 -DAX_HOST_TEST -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -Ikernel/include \
	kernel/sched/preempt.c kernel/sched/waitq.c tests/host/sched/test_preempt.c -o "$AX_TMP/test_preempt" || exit 1
timeout "${HOST_TEST_TIMEOUT:-100}" "$AX_TMP/test_preempt"
rc=$?
if [ "$rc" = 124 ]; then printf "\nFAIL preempt (timeout)\n"; exit 1; fi   # leading newline: the killed test may have left a partial line
[ "$rc" = 0 ] || exit "$rc"

# Same wait queue code on W08's real scheduler (real context switches). sched.c/switch.c are built like the
# kernel (no SSE codegen) so only threads own xmm state.
INC="-Ikernel/include -Ikernel/fs/include -Itests/host/sched/stub-include"
CF="-std=gnu11 -DAX_HOST_TEST -Wall -Wextra -Werror -O1 -g $INC"
"$CC" $CF -mgeneral-regs-only -fno-pie -c kernel/sched/sched.c -o "$AX_TMP/sched.o" || exit 1
"$CC" $CF -mgeneral-regs-only -fno-pie -c kernel/sched/switch.c -o "$AX_TMP/switch.o" || exit 1
"$CC" $CF -fno-pie -c kernel/sched/preempt.c -o "$AX_TMP/preempt_r.o" || exit 1
"$CC" $CF -fno-pie -c kernel/sched/waitq.c -o "$AX_TMP/waitq_r.o" || exit 1
"$CC" $CF -fno-pie -no-pie "$AX_TMP/sched.o" "$AX_TMP/switch.o" "$AX_TMP/preempt_r.o" "$AX_TMP/waitq_r.o" \
	tests/host/sched/arch_fpu_host.c tests/host/sched/alloc_stub.c tests/host/sched/test_waitq_real.c \
	-o "$AX_TMP/test_waitq_real" || exit 1
timeout "${HOST_TEST_TIMEOUT:-100}" "$AX_TMP/test_waitq_real"
rc=$?
if [ "$rc" = 124 ]; then printf "\nFAIL waitq_real (timeout)\n"; exit 1; fi
[ "$rc" = 0 ] || exit "$rc"

# axfs/wait.h binder (kernel/sched/wait_bind.c) on the real scheduler. kernel/fs/include comes first so L07's real
# header wins once it is in the tree; the stub-include copy is only a fallback with identical declarations.
"$CC" $CF -Ikernel/fs/include -fno-pie -no-pie "$AX_TMP/sched.o" "$AX_TMP/switch.o" "$AX_TMP/preempt_r.o" "$AX_TMP/waitq_r.o" \
	tests/host/sched/arch_fpu_host.c tests/host/sched/alloc_stub.c tests/host/sched/test_wait_bind.c \
	-o "$AX_TMP/test_wait_bind" || exit 1
timeout "${HOST_TEST_TIMEOUT:-100}" "$AX_TMP/test_wait_bind"
rc=$?
if [ "$rc" = 124 ]; then printf "\nFAIL wait_bind (timeout)\n"; exit 1; fi
exit $rc
