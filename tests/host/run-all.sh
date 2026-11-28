#!/bin/sh
# SPDX-License-Identifier: MIT
# Run all host tests (string, printk, serial) and report pass/fail for each.
# Scratch goes under ~/.cache/axiovarn/L06-W05/ (override: AX_CACHE), deleted on exit. Never /tmp.
# Exit 0 only if every test passed.
cd "$(dirname "$0")/../.." || exit 2
C=${AX_CACHE:-$HOME/.cache/axiovarn/L06-W05}
mkdir -p "$C" || exit 2
export AX_CACHE="$C"
T=$(mktemp -d "$C/hostall.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT
CC=${CC:-clang}
export CC
pass=0; fail=0; summary=""

run() {  # name, command...
  name=$1; shift
  if "$@" >"$T/$name.log" 2>&1; then
    pass=$((pass+1)); summary="$summary
PASS  $name"
  else
    fail=$((fail+1)); summary="$summary
FAIL  $name (log below)"
    sed 's/^/    /' "$T/$name.log"
  fi
}

printk_test() {
  $CC -std=gnu11 -Wall -Wextra -Ikernel/include \
    tests/host/printk/test_printk.c kernel/core/printk.c -o "$T/printk" && "$T/printk"
}

run string tests/host/string/run.sh
run printk printk_test
run serial tests/serial/run.sh

echo "$summary" | sed '1d'
echo "host tests: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
