#!/bin/sh
# SPDX-License-Identifier: MIT
# Run the host-Linux oracle probe (probe_signals.c) safely: core dumps off, scratch cwd, coredumpctl counts before/after.
# Manual tool, not part of run-all. Scratch is a private mktemp -d under ${AX_TMP:-~/.cache/axiovarn}, only that is removed.
set -u
ulimit -c 0
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
P=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$P"
T=$(mktemp -d "$P/probe-signals.XXXXXX") || exit 2
trap 'rm -rf "${T:?}"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
count() { coredumpctl list --no-pager --since "$1" 2>/dev/null | grep -c . ; }
SINCE=$(date '+%Y-%m-%d %H:%M:%S')
echo "coredumpctl lines before (since $SINCE): $(count "$SINCE") (a header/'No coredumps found' line may count)"
${CC:-cc} -std=gnu11 -Wall -Wextra -Werror -O0 "$ROOT/tests/host/syscall/probe_signals.c" -o "$T/probe" || exit 1
( cd "$T" && ./probe ); rc=$?
sleep 1
echo "coredumpctl lines after: $(count "$SINCE") ; probe rc=$rc"
exit $rc
