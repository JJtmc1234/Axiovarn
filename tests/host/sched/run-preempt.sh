#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test for preemption/wait queues (L05-W09). Builds into $AX_TMP and writes nowhere else.
# Exit: 0 pass, 77 skip (reason on the last line), anything else fail. Self-contained timeout: a hung test
# prints "FAIL preempt (timeout)" as its last line and exits 1 (HOST_TEST_TIMEOUT seconds, default 100).
cd "$(dirname "$0")/../../.." || exit 2
CC=${CC:-cc}
command -v "$CC" >/dev/null 2>&1 || { echo "$CC not installed"; exit 77; }
command -v timeout >/dev/null 2>&1 || { echo "timeout(1) not installed"; exit 77; }
if [ -z "${AX_TMP:-}" ]; then
	parent=$HOME/.cache/axiovarn/L05-W09; mkdir -p "$parent" || exit 2
	AX_TMP=$(mktemp -d "$parent/preempt.XXXXXX") || exit 2
	trap 'rm -rf "$AX_TMP"' EXIT
fi
export TMPDIR="$AX_TMP"   # compiler temporaries (cc1/as/ld) go here too, never to /tmp (RAM-backed tmpfs)
"$CC" -std=gnu11 -DAX_HOST_TEST -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -Ikernel/include \
	kernel/sched/preempt.c kernel/sched/waitq.c tests/host/sched/test_preempt.c -o "$AX_TMP/test_preempt" || exit 1
timeout "${HOST_TEST_TIMEOUT:-100}" "$AX_TMP/test_preempt"
rc=$?
if [ "$rc" = 124 ]; then printf "\nFAIL preempt (timeout)\n"; exit 1; fi   # leading newline: the killed test may have left a partial line
exit $rc
