#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test for entropy_hw.c (mocked CPUID/RDRAND/RDSEED/TSC).
# Contract: exit 0 pass, 77 skip, anything else fail. Scratch only under $AX_TMP (fallback: a
# mktemp dir under ~/.cache/axiovarn/entropy-hw-tests), never /tmp. Finishes in a few seconds.
ulimit -c 0   # never leave core files
cd "$(dirname "$0")/../../.." || exit 1
CC=${CC:-clang}
command -v "$CC" >/dev/null 2>&1 || { echo "SKIP: $CC not found"; exit 77; }
if [ -n "${AX_TMP:-}" ]; then
  mkdir -p "$AX_TMP" || exit 1
  T=$(mktemp -d "$AX_TMP/enthw.XXXXXX") || exit 1
else
  mkdir -p "$HOME/.cache/axiovarn/entropy-hw-tests" || exit 1
  T=$(mktemp -d "$HOME/.cache/axiovarn/entropy-hw-tests/enthw.XXXXXX") || exit 1
fi
trap 'rm -rf "$T"' EXIT
# Sanitizers need runtime libs; skip (not fail) if the toolchain lacks them.
echo 'int main(void){return 0;}' > "$T/probe.c"
$CC -fsanitize=address,undefined "$T/probe.c" -o "$T/probe" >/dev/null 2>&1 || { echo "SKIP: no ASan/UBSan runtime"; exit 77; }
for O in -O0 -O2; do
  $CC -std=gnu11 $O -Wall -Wextra -Werror -DAX_ENTHW_HOST_TEST -Ikernel/include \
    tests/host/entropy_hw/test_entropy_hw.c -o "$T/t" -fsanitize=address,undefined || exit 1
  timeout 60 "$T/t" || exit 1
done
