#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK xHCI host tests: builds tests/host/xhci/{test_*,fuzz}.c against the fake controller and runs them.
# Scratch: each run uses its own mktemp dir under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}; only that dir is
# removed on exit. Never /tmp. Usage: run.sh [name ...]  (basenames without .c; default all test_*.c and fuzz.c)
# A test lists the kernel sources it needs in `/* AXSRC: a.c b.c */` and extra flags in `/* AXFLAGS: ... */`.
# Env: CC (default clang), AX_SAN=0 disables ASan/UBSan.
cd "$(dirname "$0")/../../.." || exit 2
CC=${CC:-clang}
C=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$C" || exit 2
T=$(mktemp -d "$C/xhci.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT INT TERM
export TMPDIR="$T"
ulimit -c 0
D=tests/host/xhci
SAN=""
if [ "${AX_SAN:-1}" != 0 ]; then
  echo 'int main(void){return 0;}' > "$T/san.c"
  if $CC -fsanitize=address,undefined "$T/san.c" -o "$T/san" 2>/dev/null && "$T/san" 2>/dev/null; then
    SAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined -g"
  fi
fi
export ASAN_OPTIONS=abort_on_error=0:handle_abort=0:handle_segv=0:handle_sigbus=0:handle_sigill=0:handle_sigfpe=0:detect_leaks=1:exitcode=1 UBSAN_OPTIONS=halt_on_error=1:exitcode=1
if [ $# -gt 0 ]; then names="$*"; else names=$(cd $D && ls test_*.c fuzz.c 2>/dev/null | sed 's/\.c$//'); fi
pass=0; fail=0; summary=""
for n in $names; do
  src=$D/$n.c
  [ -f "$src" ] || { echo "no such test: $src"; fail=$((fail+1)); summary="$summary
FAIL  $n (missing)"; continue; }
  extra=$(sed -n 's/.*AXSRC:[[:space:]]*\(.*\)/\1/p' "$src" | head -1 | sed 's/[[:space:]]*\*\/.*//')
  flags=$(sed -n 's/.*AXFLAGS:[[:space:]]*\(.*\)/\1/p' "$src" | head -1 | sed 's/[[:space:]]*\*\/.*//')
  if $CC -std=gnu11 -Wall -Wextra $SAN -Ikernel/include -I$D -Itests/host/dma -Itests/host/pci $flags \
       "$src" $D/fakexhci.c tests/host/dma/fake_phys.c $extra -o "$T/$n" >"$T/$n.log" 2>&1 && "$T/$n" >>"$T/$n.log" 2>&1; then
    pass=$((pass+1)); summary="$summary
PASS  $n"
    [ -n "$VERBOSE" ] && cat "$T/$n.log"
  else
    fail=$((fail+1)); summary="$summary
FAIL  $n (log below)"
    sed 's/^/    /' "$T/$n.log"
  fi
done
echo "=== MOCK xHCI host tests (fake controller, not hardware) ==="
echo "$summary" | sed '/^$/d'
echo "passed $pass, failed $fail"
[ "$fail" -eq 0 ]
