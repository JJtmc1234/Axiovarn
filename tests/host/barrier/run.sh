#!/bin/sh
# SPDX-License-Identifier: MIT
# Barrier header compile check: strict warnings, hosted and freestanding, then run.
# Scratch: ~/.cache/axiovarn/L11-W09/. Host-tested only.
cd "$(dirname "$0")/../../.." || exit 2
ulimit -c 0
export ASAN_OPTIONS=abort_on_error=0:handle_abort=0:exitcode=1 UBSAN_OPTIONS=abort_on_error=0:handle_abort=0:exitcode=1 MSAN_OPTIONS=exitcode=1
CC=${CC:-clang}
C=${AX_CACHE:-$HOME/.cache/axiovarn/L11-W09}; mkdir -p "$C" || exit 2
T=$(mktemp -d "$C/barrier.XXXXXX") || exit 2; trap 'rm -rf "$T"' EXIT
F="-std=gnu11 -Wall -Wextra -Werror -Ikernel/include"
$CC $F -fsyntax-only -ffreestanding -mno-red-zone -mno-sse tests/host/barrier/test_barrier.c || exit 1
$CC $F -O0 tests/host/barrier/test_barrier.c -o "$T/b0" && "$T/b0" || exit 1
$CC $F -O2 tests/host/barrier/test_barrier.c -o "$T/b2" && "$T/b2" || exit 1
# x86-64 only: the real fences must be emitted (compiler barrier alone is not enough for mb/rmb/wmb).
if [ "$(uname -m)" = x86_64 ] && command -v objdump >/dev/null; then
  objdump -d "$T/b2" | rg -q 'mfence' || { echo "barrier: no mfence emitted"; exit 1; }
  objdump -d "$T/b2" | rg -q 'lfence' || { echo "barrier: no lfence emitted"; exit 1; }
  objdump -d "$T/b2" | rg -q 'sfence' || { echo "barrier: no sfence emitted"; exit 1; }
fi
echo "barrier: compile check passed"
