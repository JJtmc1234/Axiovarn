#!/bin/sh
# SPDX-License-Identifier: MIT
# Host unit test of kernel/syscall (dispatcher, usercopy, handlers) with ASan+UBSan. Owner: L05-W10.
# Scratch under $AX_TMP (set by tests/host/run-all.sh), else $AX_CACHE, else ~/.cache/axiovarn/L05-W10 (never /tmp), deleted on exit.
# Exit codes: 0 pass, 77 skip (no C compiler; reason on the last line), anything else fail. Output uses AXV-TEST markers; exit 0 only if fail=0.
set -e
cd "$(dirname "$0")/../../.."
C=${AX_TMP:-${AX_CACHE:-$HOME/.cache/axiovarn/L05-W10}}
CC=${CC:-clang}
command -v "$CC" >/dev/null 2>&1 || { echo "syscall host test: no C compiler ($CC)"; exit 77; }
# ASan gives each call a fresh fake stack by default; turn that off so the "staging is zeroed" test can see stack residue
export ASAN_OPTIONS="detect_stack_use_after_return=0${ASAN_OPTIONS:+:$ASAN_OPTIONS}"
mkdir -p "$C"
export TMPDIR="$C"   # the compiler writes its intermediates here, never /tmp (RAM-backed)
T=$(mktemp -d "$C/syscall.XXXXXX"); trap 'rm -rf "$T"' EXIT
"$CC" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Ikernel/include \
  tests/host/syscall/syscall_test.c kernel/syscall/dispatch.c kernel/syscall/usercopy.c kernel/syscall/handlers.c -o "$T/t"
"$T/t"
