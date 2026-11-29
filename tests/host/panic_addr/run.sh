#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test for kernel/arch/x86_64/panic_addr.h (hardened panic address masking). Host-tested, not QEMU-verified.
# Negative controls: mutated copies of the header must make the test FAIL (image end off by one; PHYS not masked; kernel-half threshold moved
# into the hole). If a mutant passes, this script fails. Writes only under $AX_TMP. Exit 77 = skip (no compiler).
here=$(cd "$(dirname "$0")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
: "${AX_TMP:?AX_TMP not set (run via tests/host/run-all.sh)}"
CC=${CC:-gcc}
command -v "$CC" >/dev/null 2>&1 || { echo "$CC not installed"; exit 77; }
TMPDIR=$AX_TMP; export TMPDIR
SAN=""
echo 'int main(void){return 0;}' > "$AX_TMP/probe.c"
if $CC -fsanitize=address,undefined "$AX_TMP/probe.c" -o "$AX_TMP/probe" 2>/dev/null && "$AX_TMP/probe"; then SAN="-fsanitize=address,undefined"; fi
hdr="$root/kernel/arch/x86_64/panic_addr.h"
build() { $CC -std=gnu11 -Wall -Wextra -Werror -O1 -g $SAN -I"$here/.." -DPA_HDR="\"$1\"" -o "$2" "$here/test_panic_addr.c"; }
build "$hdr" "$AX_TMP/pa" || exit 1
"$AX_TMP/pa" || exit 1
sed 's/v >= kstart \&\& v < kend/v >= kstart \&\& v <= kend/' "$hdr" > "$AX_TMP/mut_end.h"
sed 's/if (kind == AX_PA_PHYS) {/if (kind == 99) {/' "$hdr" > "$AX_TMP/mut_phys.h"
sed 's/#define AX_PA_KERNEL_HALF 0xFFFF800000000000ull/#define AX_PA_KERNEL_HALF 0xFFFF000000000000ull/' "$hdr" > "$AX_TMP/mut_half.h"
for m in mut_end mut_phys mut_half; do
  cmp -s "$hdr" "$AX_TMP/$m.h" && { echo "mutant $m did not change the header (pattern drifted): FAIL"; exit 1; }
  build "$AX_TMP/$m.h" "$AX_TMP/$m" || exit 1
  if "$AX_TMP/$m" >"$AX_TMP/$m.out" 2>&1; then echo "NEGATIVE CONTROL FAILED: $m passed"; exit 1; fi
  echo "AXV-TEST PASS host_panic_addr.negative_control_$m (mutant detected: $(grep -c 'AXV-TEST FAIL' "$AX_TMP/$m.out") case(s) failed)"
done
exit 0
