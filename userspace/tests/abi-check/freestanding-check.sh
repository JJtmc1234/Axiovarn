#!/bin/sh
# SPDX-License-Identifier: MIT
# syscall.h and abi_types.h must compile freestanding: no libc, only the compiler's own headers; twice, both orders.
cd "$(dirname "$0")/../../.." || exit 2
CC=${CC:-gcc}; B=${AXV_TMPDIR:-$HOME/.cache/axiovarn/abi-check}; mkdir -p "$B"
D=$(mktemp -d "$B/freestanding.XXXXXX") || exit 2; trap 'rm -rf "$D"' EXIT   # private; only this dir is removed
F="$D/fs.c"
CINC=$($CC -print-file-name=include)
printf '#include <ax/syscall.h>\n#include <ax/abi_types.h>\n#include <ax/syscall.h>\n#include <ax/abi_types.h>\nint x;\n' > "$F"
printf '#include <ax/abi_types.h>\n#include <ax/syscall.h>\nint y;\n' > "$D/fs2.c"
echo "AXV-TEST BEGIN abi_freestanding"; fail=0
for f in "$F" "$D/fs2.c"; do
  if $CC -std=c11 -ffreestanding -nostdinc -isystem "$CINC" -Wall -Wextra -Werror -pedantic -Ikernel/include -fsyntax-only "$f"; then
    echo "AXV-TEST PASS abi_freestanding.$(basename $f)"; else echo "AXV-TEST FAIL abi_freestanding.$(basename $f)"; fail=$((fail+1)); fi
done
# negative control: an extra non-compiler include must be rejected by -nostdinc
printf '#include <ax/abi_types.h>\n#include <stdio.h>\n' > "$D/fs3.c"
if $CC -std=c11 -ffreestanding -nostdinc -isystem "$CINC" -Ikernel/include -fsyntax-only "$D/fs3.c" 2>/dev/null; then
  echo "AXV-TEST FAIL abi_freestanding.negative_stdio_rejected"; fail=$((fail+1)); else echo "AXV-TEST PASS abi_freestanding.negative_stdio_rejected"; fi
echo "AXV-TEST END abi_freestanding pass=$((3-fail)) fail=$fail skip=0"
exit $fail
