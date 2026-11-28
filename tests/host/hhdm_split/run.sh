#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test for split() in kernel/mm/hhdm_ro.c (T034 F2). Plain gcc/clang, no QEMU: "host-tested, not QEMU-verified".
# Negative controls: two mutated copies of the source (drop the NX bit from the copied attributes, skip the PAT move 12->7)
# must make the test FAIL; if a mutant passes, this script fails. Writes only under $AX_TMP. Exit 77 = skip (no compiler).
here=$(cd "$(dirname "$0")" && pwd -P)
root=$(cd "$here/../../.." && pwd -P)
: "${AX_TMP:?AX_TMP not set (run via tests/host/run-all.sh)}"
CC=${CC:-gcc}
TMPDIR=$AX_TMP; export TMPDIR   # compiler temporaries stay under the private dir
command -v "$CC" >/dev/null 2>&1 || { echo "$CC not installed"; exit 77; }
SAN=""
echo 'int main(void){return 0;}' > "$AX_TMP/probe.c"
if $CC -fsanitize=address,undefined "$AX_TMP/probe.c" -o "$AX_TMP/probe" 2>/dev/null && "$AX_TMP/probe"; then SAN="-fsanitize=address,undefined"; fi
src="$root/kernel/mm/hhdm_ro.c"
build() { # <source> <out>
  $CC -std=gnu11 -Wall -Wextra -Werror -O1 -g $SAN -I"$root/kernel/include" -I"$here/.." \
    -DHHDM_RO_SRC="\"$1\"" -o "$2" "$here/test_split.c"
}
build "$src" "$AX_TMP/split" || exit 1
"$AX_TMP/split" || exit 1
# mutant 1: attributes copied without the NX bit
sed 's/uint64_t attr = e & ~(ADDR_ | PS_ | PAT2M);/uint64_t attr = e \& ~(ADDR_ | PS_ | PAT2M | (1ull << 63));/' "$src" > "$AX_TMP/mut_nx.c"
# mutant 2: PAT left in bit 12 for 4 KiB children (no move to bit 7)
sed 's/if (level == 2 \&\& (e \& PAT2M))/if (0)/' "$src" > "$AX_TMP/mut_pat.c"
for m in mut_nx mut_pat; do
  cmp -s "$src" "$AX_TMP/$m.c" && { echo "mutant $m did not change the source (pattern drifted): FAIL"; exit 1; }
  build "$AX_TMP/$m.c" "$AX_TMP/$m" || exit 1
  if "$AX_TMP/$m" >"$AX_TMP/$m.out" 2>&1; then echo "NEGATIVE CONTROL FAILED: $m passed"; exit 1; fi
  echo "AXV-TEST PASS host_hhdm_split.negative_control_$m (mutant detected: $(grep -c 'AXV-TEST FAIL' "$AX_TMP/$m.out") case(s) failed)"
done
exit 0
