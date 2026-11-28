#!/bin/sh
# SPDX-License-Identifier: MIT
# T023 W09 host tests: addr, barrier, delay. Host-tested only. Exit 0 iff all pass.
cd "$(dirname "$0")/../.." || exit 2
ulimit -c 0
export ASAN_OPTIONS=abort_on_error=0:handle_abort=0:exitcode=1 UBSAN_OPTIONS=abort_on_error=0:handle_abort=0:exitcode=1 MSAN_OPTIONS=exitcode=1
CC=${CC:-clang}
C=${AX_CACHE:-$HOME/.cache/axiovarn/L11-W09}; mkdir -p "$C" || exit 2
T=$(mktemp -d "$C/t023.XXXXXX") || exit 2; trap 'rm -rf "$T"' EXIT
F="-std=gnu11 -Wall -Wextra -Werror -Ikernel/include"
rc=0
step() { n=$1; shift; if "$@" >"$T/$n.log" 2>&1; then echo "PASS $n  ($(tail -n1 "$T/$n.log"))"; else echo "FAIL $n"; sed 's/^/    /' "$T/$n.log"; rc=1; fi; }
addr()  { $CC $F tests/host/addr/test_addr.c kernel/mm/addr.c -o "$T/a" && "$T/a"; }
delay() { $CC $F tests/host/delay/test_delay.c kernel/core/delay.c -o "$T/d" && "$T/d"; }
step addr addr; step barrier tests/host/barrier/run.sh; step delay delay
exit $rc
