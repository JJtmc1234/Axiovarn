#!/bin/sh
# Layout check: ax/abi_types.h vs host Linux uapi headers. AXV-TEST output. Run from anywhere.
# Negative mode: layout-check.sh --negative mutates a copy of the header and expects failure.
cd "$(dirname "$0")/../../.." || exit 2
CC=${CC:-gcc}; INC=kernel/include
check() { # $1 include dir; prints failures
  fail=0
  for f in layout-check layout-check-dirent; do
    if out=$($CC -std=gnu11 -Wall -Wextra -Werror -I"$1" -fsyntax-only userspace/tests/abi-check/$f.c 2>&1); then
      echo "AXV-TEST PASS abi_layout.$f"
    else
      echo "AXV-TEST FAIL abi_layout.$f # $(echo "$out" | grep -m1 'static assertion failed\|error:')"; fail=$((fail+1))
    fi
  done
  return $fail
}
if [ "$1" = "--negative" ]; then
  D=${AXV_TMPDIR:-$HOME/.cache/axiovarn/abi-check}; mkdir -p "$D"; T=$(mktemp -d "$D/neg.XXXXXX"); mkdir -p "$T/ax"; cp $INC/ax/*.h "$T/ax/"
  sed -i 's/int32_t si_code;/int16_t si_code;/; s/uint64_t st_ino;/uint32_t st_ino;/; s/#define AX_TCGETS     0x5401/#define AX_TCGETS     0x5499/; s/AX_O_NOFOLLOW  0400000/AX_O_NOFOLLOW  0400001/; s/AX_O_SYNC      04010000/AX_O_SYNC      04000000/' "$T/ax/abi_types.h"
  echo "AXV-TEST BEGIN abi_layout_negative"
  check "$T"; n=$?; rm -rf "$T"
  [ "$n" -ge 1 ] && echo "AXV-TEST PASS abi_layout_negative.detects_mutation" || echo "AXV-TEST FAIL abi_layout_negative.detects_mutation"
  echo "AXV-TEST END abi_layout_negative pass=$([ $n -ge 1 ] && echo 1 || echo 0) fail=$([ $n -ge 1 ] && echo 0 || echo 1) skip=0"
  [ "$n" -ge 1 ]; exit $?
fi
echo "AXV-TEST BEGIN abi_layout"
check $INC; n=$?
echo "AXV-TEST END abi_layout pass=$((2-n)) fail=$n skip=0"
exit $n
