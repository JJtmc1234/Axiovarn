#!/bin/sh
# Builds and runs libc-check.c, then the negative control (-DAX_NEG must FAIL). Scratch under ~/.cache.
cd "$(dirname "$0")/../../.." || exit 2
D=${AXV_TMPDIR:-$HOME/.cache/axiovarn/abi-check}; mkdir -p "$D"
CC=${CC:-gcc}; S=userspace/tests/abi-check/libc-check.c
$CC -std=gnu11 -Wall -Wextra -Werror -Ikernel/include -o "$D/libc-check" $S || exit 2
"$D/libc-check"; rc=$?
$CC -std=gnu11 -Wall -Wextra -Werror -DAX_NEG -Ikernel/include -o "$D/libc-check-neg" $S || exit 2
echo "AXV-TEST BEGIN abi_libc_negative"
if "$D/libc-check-neg" >"$D/neg.out" 2>&1; then echo "AXV-TEST FAIL abi_libc_negative.detects_wrong_minor"; neg=1
else echo "AXV-TEST PASS abi_libc_negative.detects_wrong_minor"; grep FAIL "$D/neg.out" | sed 's/^/  seen: /'; neg=0; fi
echo "AXV-TEST END abi_libc_negative pass=$((1-neg)) fail=$neg skip=0"
rm -f "$D/libc-check" "$D/libc-check-neg" "$D/neg.out"
[ $rc -eq 0 ] && [ $neg -eq 0 ]
