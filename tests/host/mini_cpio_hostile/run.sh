#!/bin/sh
# SPDX-License-Identifier: MIT
# Hostile-archive host test of ax_mini_cpio_find (kernel/core/mini_cpio.c). HOST only; run-all contract: 0 pass, 77 skip, else fail.
#   run.sh            build hostile.c + mini_cpio.c with ASan+UBSan (gcc and clang, whichever exist; at least one) and run it
#   run.sh --negative additionally prove the harness discriminates: three mutants of mini_cpio.c (drop the filesize bound, the
#                     namesize bound, the NUL check) must each make it FAIL (a failing exit or an ASan report)
# The binary links tests/common/ax_nodump.c (AX_NODUMP_OBJ from run-all, else built here) and refuses to run if the process is
# still dumpable, so a sanitizer abort never leaves a core dump. A case count or byte-flip count other than the EXACT expected
# numbers = FAIL (a silently shortened test cannot pass). Writes only under $AX_TMP (or a private mktemp dir under ~/.cache/axiovarn, removed on exit); never /tmp.
set -u
cd "$(dirname "$0")/../../.." || exit 2
EXPECT_CASES=310; EXPECT_FLIPS=1456   # exact: dropping any case or any byte-flip value changes these and fails
neg=0; { [ "${1:-}" = "--negative" ] || [ "${AX_HOSTILE_NEG:-0}" = 1 ]; } && neg=1
if [ -n "${AX_TMP:-}" ]; then T=$AX_TMP/mchost; mkdir -p "$T" || exit 1
else
  base=${AX_CACHE:-$HOME/.cache/axiovarn}/mini-cpio-hostile
  case $base in /tmp/*) echo "run.sh: refusing /tmp" >&2; exit 2;; esac
  mkdir -p "$base" && own=$(mktemp -d "$base/run.XXXXXX") || exit 1
  trap 'rm -rf "${own:?}"' EXIT
  T=$own
fi
ND=${AX_NODUMP_OBJ:-}
if [ -z "$ND" ] || [ ! -f "$ND" ]; then
  ND=$T/ax_nodump.o
  cc -O2 -c -o "$ND" tests/common/ax_nodump.c || { echo "AXV-TEST FAIL mini_cpio_hostile cannot build ax_nodump.c"; exit 1; }
fi
CCS=""; for c in gcc clang; do command -v "$c" >/dev/null 2>&1 && CCS="$CCS $c"; done
[ -n "$CCS" ] || { echo "no gcc or clang"; exit 77; }
export ASAN_OPTIONS=abort_on_error=0:detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:abort_on_error=0
rc=0
build() {  # build CC SRC OUT
  "$1" -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -DAX_HOST_TEST \
    -Ikernel/include -o "$3" tests/host/mini_cpio_hostile/hostile.c "$2" "$ND"
}
for c in $CCS; do
  build "$c" kernel/core/mini_cpio.c "$T/t_$c" || { echo "AXV-TEST FAIL mini_cpio_hostile build ($c)"; exit 1; }
  "$T/t_$c" > "$T/o_$c.log" 2>&1; r=$?
  rg -v '^AXV-TEST PASS' "$T/o_$c.log" | head -20
  cases=$(sed -n 's/^# cases=\([0-9]*\) flips=.*/\1/p' "$T/o_$c.log"); flips=$(sed -n 's/^# cases=[0-9]* flips=\([0-9]*\) fails=.*/\1/p' "$T/o_$c.log")
  if [ "$r" != 0 ]; then echo "AXV-TEST FAIL mini_cpio_hostile.$c rc=$r"; rc=1
  elif [ "${cases:-0}" != "$EXPECT_CASES" ] || [ "${flips:-0}" != "$EXPECT_FLIPS" ]; then
    echo "AXV-TEST FAIL mini_cpio_hostile.$c ran ${cases:-0} cases / ${flips:-0} flips, expected $EXPECT_CASES / $EXPECT_FLIPS"; rc=1
  else echo "AXV-TEST PASS mini_cpio_hostile.$c $cases cases, $flips flips, ASan+UBSan clean, non-dumpable"; fi
done
if [ "$neg" = 1 ]; then
  c=${CCS# }; c=${c%% *}
  i=0
  for expr in \
    's/if (fsize > len - data_off) return AX_MINI_CPIO_EINVAL;//' \
    's/if (nsize > len - name_off) return AX_MINI_CPIO_EINVAL;//' \
    's/if (base\[name_off + nsize - 1\] != 0) return AX_MINI_CPIO_EINVAL;//'; do
    i=$((i+1))
    sed "$expr" kernel/core/mini_cpio.c > "$T/mut$i.c"
    if cmp -s "$T/mut$i.c" kernel/core/mini_cpio.c; then echo "AXV-TEST FAIL mini_cpio_hostile.mutant$i did not change the source"; rc=1; continue; fi
    build "$c" "$T/mut$i.c" "$T/tm$i" || { echo "AXV-TEST FAIL mini_cpio_hostile.mutant$i build"; rc=1; continue; }
    if "$T/tm$i" > "$T/om$i.log" 2>&1; then echo "AXV-TEST FAIL mini_cpio_hostile.mutant$i NOT detected"; rc=1
    else echo "AXV-TEST PASS mini_cpio_hostile.mutant$i detected ($(rg -c 'AddressSanitizer|AXV-TEST FAIL' "$T/om$i.log") report lines)"; fi
  done
fi
if [ "$neg" = 1 ]; then
  # the count guard itself: a copy of hostile.c with 9 cases dropped, and one with the byte-flip values cut to 1, must be rejected
  j=0
  for expr in 's/nl <= 9; nl++/nl <= 0; nl++/' 's/{ 0x00, 0xFF, 0x30, 0x46 }/{ 0x00 }/'; do
    j=$((j+1)); sed "$expr" tests/host/mini_cpio_hostile/hostile.c > "$T/h$j.c"
    if cmp -s "$T/h$j.c" tests/host/mini_cpio_hostile/hostile.c; then echo "AXV-TEST FAIL mini_cpio_hostile.guard$j did not change the source"; rc=1; continue; fi
    "$c" -std=gnu11 -O1 -fsanitize=address,undefined -DAX_HOST_TEST -Ikernel/include -o "$T/g$j" "$T/h$j.c" kernel/core/mini_cpio.c "$ND" 2>/dev/null || { echo "AXV-TEST FAIL mini_cpio_hostile.guard$j build"; rc=1; continue; }
    "$T/g$j" > "$T/og$j.log" 2>&1
    gc=$(sed -n 's/^# cases=\([0-9]*\) flips=.*/\1/p' "$T/og$j.log"); gf=$(sed -n 's/^# cases=[0-9]* flips=\([0-9]*\) fails=.*/\1/p' "$T/og$j.log")
    if [ "$gc" = "$EXPECT_CASES" ] && [ "$gf" = "$EXPECT_FLIPS" ]; then echo "AXV-TEST FAIL mini_cpio_hostile.guard$j shortened test NOT detected"; rc=1
    else echo "AXV-TEST PASS mini_cpio_hostile.guard$j shortened test rejected ($gc cases / $gf flips)"; fi
  done
fi
exit $rc
