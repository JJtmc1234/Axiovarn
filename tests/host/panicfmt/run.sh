#!/bin/sh
# SPDX-License-Identifier: MIT
# panic_fmt.h host test (clang and gcc, -Werror, ASan/UBSan are NOT used: no signals, no core dumps). Scratch: a private mktemp -d under $AX_TMP (default ~/.cache/axiovarn), removed on exit.
cd "$(dirname "$0")/../../.." || exit 2
ROOT=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$ROOT" || exit 2
T=$(mktemp -d "$ROOT/panicfmt.XXXXXX") || exit 2; trap 'rm -rf "$T"' EXIT
for CC in clang gcc; do
  $CC -std=gnu11 -Wall -Wextra -Werror -O1 tests/host/panicfmt/test_panicfmt.c -o "$T/t" && "$T/t" || exit 1
  $CC -std=gnu11 -Wall -Wextra -Werror -ffreestanding -mno-red-zone -mno-sse -mno-mmx -mcmodel=kernel -fno-pic -Wno-unused-function -fsyntax-only -x c kernel/arch/x86_64/panic_fmt.h || exit 1
done
echo "panicfmt: pass"
