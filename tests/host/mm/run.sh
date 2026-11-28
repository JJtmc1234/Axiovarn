#!/bin/sh
# SPDX-License-Identifier: MIT
# mm host suites (heap, pmm, walk, map; aspace etc. as they are added). Out of tree, writes only under $AX_TMP.
# Exit 0 pass, 77 skip (no sanitizer-capable compiler, or no suite had its source), else fail.
# Host-tested, not QEMU-verified.
here=$(cd "$(dirname "$0")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
: "${AX_TMP:?AX_TMP not set (run via tests/host/run-all.sh)}"
CC=${CC:-gcc}
command -v "$CC" >/dev/null 2>&1 || { echo "$CC not installed"; exit 77; }
echo 'int main(void){return 0;}' > "$AX_TMP/probe.c"
$CC -fsanitize=address,undefined "$AX_TMP/probe.c" -o "$AX_TMP/probe" 2>/dev/null && "$AX_TMP/probe" \
  || { echo "$CC has no working ASan/UBSan"; exit 77; }
make -s -C "$here" CC="$CC" KSRC="$root/kernel" INFRA_DIR="$here" OUT="$AX_TMP" test >"$AX_TMP/out.txt" 2>&1
rc=$?
cat "$AX_TMP/out.txt"
[ $rc -ne 0 ] && exit $rc
grep -q '^AXV-TEST PASS host_mm_' "$AX_TMP/out.txt" && exit 0
echo "no mm suite had its sources (implementation not present)"; exit 77
