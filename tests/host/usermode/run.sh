#!/bin/sh
# SPDX-License-Identifier: MIT
# Host tests of the x86-64 user-mode pieces (test_fixup, test_usermode_stack), with ASan+UBSan. Owner: L05-W12.
# Scratch: $AX_TMP (set by tests/host/run-all.sh), else ~/.cache/axiovarn/L05-W12 (never /tmp); deleted on exit.
# Nothing is written outside it. Exit: 0 pass, 77 skip (no C compiler; reason on the last line), anything else fail.
# Output uses AXV-TEST markers; each test exits nonzero if any CHECK failed.
set -e
cd "$(dirname "$0")/../../.."
C=${AX_TMP:-${AX_CACHE:-$HOME/.cache/axiovarn/L05-W12}}
CC=${CC:-clang}
command -v "$CC" >/dev/null 2>&1 || { echo "usermode host tests: no C compiler ($CC)"; exit 77; }
mkdir -p "$C"
T=$(mktemp -d "$C/usermode.XXXXXX"); trap 'rm -rf "$T"' EXIT
export TMPDIR="$T"   # compiler temp files stay inside the scratch dir
FL="-std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined -Ikernel/include"
"$CC" $FL tests/host/usermode/test_fixup.c kernel/arch/x86_64/fixup.c -o "$T/fixup"
"$CC" $FL tests/host/usermode/test_usermode_stack.c kernel/arch/x86_64/usermode_stack.c -o "$T/stack"
"$T/fixup"
"$T/stack"
