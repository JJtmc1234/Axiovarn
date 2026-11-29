#!/bin/sh
# SPDX-License-Identifier: MIT
# refclk host suite (T006 clock, idempotent init, SMP-safe synthetic clock). Builds out of tree under $AX_TMP.
# PASS only if (a) the real build passes all suites AND (b) both negative controls (mutated copies of tsc.c)
# FAIL as designed: noidem (early return removed -> the "twice" cases fail) and nonatomic (plain +=
# loses updates in the two-thread test). Exit 77 if there is no sanitizer-capable compiler or no pthreads.
# Host-tested, not QEMU-verified.
here=$(cd "$(dirname "$0")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
ROOT=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$ROOT"
T=$(mktemp -d "$ROOT/refclk.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
CC=${CC:-gcc}
command -v "$CC" >/dev/null 2>&1 || { echo "$CC not installed"; exit 77; }
echo 'int main(void){return 0;}' > "$T/probe.c"
$CC -fsanitize=address,undefined "$T/probe.c" -o "$T/probe" 2>/dev/null && "$T/probe" \
  || { echo "$CC has no working ASan/UBSan"; exit 77; }
# ASan/UBSan must exit with a status, not abort (no SIGABRT, no core dump popup)
export ASAN_OPTIONS=abort_on_error=0:detect_leaks=1 UBSAN_OPTIONS=abort_on_error=0
mkdir -p "$T/out" "$T/mut"
make -s -C "$here" -f clock.mk CC="$CC" KSRC="$root/kernel" OUT="$T/out" test >"$T/real.txt" 2>&1
rc=$?
cat "$T/real.txt"
[ $rc -ne 0 ] && { echo "AXV-TEST FAIL refclk.real_build (rc=$rc)"; exit 1; }
grep -q 'AXV-TEST END refclk_clock pass=[1-9][0-9]* fail=0' "$T/real.txt" || { echo "AXV-TEST FAIL refclk.no_clock_summary"; exit 1; }
make -s -C "$here" -f clock.mk CC="$CC" KSRC="$root/kernel" AX_TMP="$T" MUT="$T/mut" control >"$T/control.txt" 2>&1
crc=$?
sed "s/AXV-TEST FAIL/expected-failure(control)/; s/AXV-TEST PASS/control-pass/" "$T/control.txt"
if [ $crc -ne 0 ] || ! grep -q 'control noidem: FAILS as required' "$T/control.txt" \
   || ! grep -q 'control nonatomic: FAILS as required' "$T/control.txt"; then
	echo "AXV-TEST FAIL refclk.negative_controls (rc=$crc): a control did not fail as designed"; exit 1
fi
echo "AXV-TEST PASS refclk.real_and_controls"
exit 0
