#!/bin/sh
# Builds and runs libc-check.c, then the negative control (-DAX_NEG must FAIL). Scratch under ~/.cache.
cd "$(dirname "$0")/../../.." || exit 2
D=${AXV_TMPDIR:-$HOME/.cache/axiovarn/abi-check}; mkdir -p "$D"
CC=${CC:-gcc}; S=userspace/tests/abi-check/libc-check.c
$CC -std=gnu11 -Wall -Wextra -Werror -Ikernel/include -o "$D/libc-check" $S || exit 2
"$D/libc-check"; rc=$?
$CC -std=gnu11 -Wall -Wextra -Werror -DAX_NEG -Ikernel/include -o "$D/libc-check-neg" $S || exit 2
# compile-time negative: mutated constants must be rejected by the glibc static asserts
mkdir -p "$D/neg/ax"; cp kernel/include/ax/*.h "$D/neg/ax/"
sed -i 's/AX_ICANON 02/AX_ICANON 03/; s/AX_SIGTSTP 20/AX_SIGTSTP 21/; s/AX_TIOCGPGRP 0x540F/AX_TIOCGPGRP 0x5499/' "$D/neg/ax/abi_types.h"
echo "AXV-TEST BEGIN abi_libc_negative"
if $CC -std=gnu11 -I"$D/neg" -fsyntax-only $S >"$D/neg.out" 2>&1; then echo "AXV-TEST FAIL abi_libc_negative.static_asserts_catch_mutation"; neg2=1
else echo "AXV-TEST PASS abi_libc_negative.static_asserts_catch_mutation"; grep -o 'static assertion failed: "[^"]*"' "$D/neg.out" | sed 's/^/  seen: /'; neg2=0; fi
rm -rf "$D/neg"
if "$D/libc-check-neg" >"$D/neg.out" 2>&1; then echo "AXV-TEST FAIL abi_libc_negative.detects_wrong_minor"; neg=1
else echo "AXV-TEST PASS abi_libc_negative.detects_wrong_minor"; grep FAIL "$D/neg.out" | sed 's/^/  seen: /'; neg=0; fi
echo "AXV-TEST END abi_libc_negative pass=$((2-neg-neg2)) fail=$((neg+neg2)) skip=0"
rm -f "$D/libc-check" "$D/libc-check-neg" "$D/neg.out"
[ $rc -eq 0 ] && [ $neg -eq 0 ] && [ $neg2 -eq 0 ]
