#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK PCI host tests: builds tests/host/pci/{test_*,fuzz}.c against the fake bus and runs them.
# Scratch: each run uses its own mktemp dir under ~/.cache/axiovarn/host-tests/ (override: AX_CACHE); only that run dir is deleted on exit. Never /tmp.
# Usage: run.sh [name ...]   names are test basenames without .c (default: all test_*.c and fuzz.c)
# A test may list kernel sources it needs in a line:   /* AXSRC: kernel/drivers/pci/pci_access.c ... */
# and extra compiler flags in:                          /* AXFLAGS: -DAX_PCI_LEGACY_MOCK_PORTS */
# Env: CC (default clang), AX_SAN=0 disables ASan/UBSan (default: on when the toolchain supports it).
cd "$(dirname "$0")/../../.." || exit 2
CC=${CC:-clang}
C=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$C" || exit 2
T=$(mktemp -d "$C/pci.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT INT TERM
export TMPDIR="$T"   # compiler temp files stay in the cache dir, never /tmp
export ASAN_OPTIONS="${ASAN_OPTIONS:+$ASAN_OPTIONS:}abort_on_error=0"; export UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}abort_on_error=0"   # exit with a status, never SIGABRT
D=tests/host/pci
SAN=""
if [ "${AX_SAN:-1}" != 0 ]; then
  echo 'int main(void){return 0;}' > "$T/san.c"
  if $CC -fsanitize=address,undefined "$T/san.c" -o "$T/san" 2>/dev/null && "$T/san" 2>/dev/null; then
    SAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined -g"
  fi
fi
if [ $# -gt 0 ]; then names="$*"; else
  names=$(cd $D && ls test_*.c fuzz.c 2>/dev/null | sed 's/\.c$//')
fi
pass=0; fail=0; summary=""
for n in $names; do
  src=$D/$n.c
  [ -f "$src" ] || { echo "no such test: $src"; fail=$((fail+1)); summary="$summary
FAIL  $n (missing)"; continue; }
  extra=$(sed -n 's/.*AXSRC:[[:space:]]*\(.*[^[:space:]*/]\).*/\1/p' "$src" | head -1 | sed 's/[[:space:]]*\*\/.*//')
  flags=$(sed -n 's/.*AXFLAGS:[[:space:]]*\(.*\)/\1/p' "$src" | head -1 | sed 's/[[:space:]]*\*\/.*//')
  if $CC -std=gnu11 -Wall -Wextra -include tests/host/axnodump.h $SAN -Ikernel/include -I$D $flags \
       "$src" $D/fakebus.c $D/fakebus_ports.c $extra -o "$T/$n" >"$T/$n.log" 2>&1 && "$T/$n" >>"$T/$n.log" 2>&1; then
    pass=$((pass+1)); summary="$summary
PASS  $n"
    [ -n "$VERBOSE" ] && cat "$T/$n.log"
  else
    fail=$((fail+1)); summary="$summary
FAIL  $n (log below)"
    sed 's/^/    /' "$T/$n.log"
  fi
done
echo "=== MOCK PCI host tests (fake bus, not hardware) ==="
echo "$summary" | sed '/^$/d'
echo "passed $pass, failed $fail"
[ "$fail" -eq 0 ]
