#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test of kernel/lib/string.c against the real libc, plus kernel-flags
# build checks. Scratch goes under ~/.cache/axiovarn/host-tests/, deleted on exit.
# Env: AX_STRING_SRC=<file> tests that file instead of kernel/lib/string.c
# (used for mutation checks). HOST_CCS="clang gcc" selects host compilers.
set -e
cd "$(dirname "$0")/../../.."
C=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$C"
T=$(mktemp -d "$C/string.XXXXXX"); trap 'rm -rf "$T"' EXIT
SRC=${AX_STRING_SRC:-kernel/lib/string.c}
HOST_CCS=${HOST_CCS:-"clang gcc"}
ran=0
for cc in $HOST_CCS; do
  command -v "$cc" >/dev/null 2>&1 || { echo "skip $cc (not installed)"; continue; }
  for san in "" "-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer"; do
    # our code: renamed ax_* so it cannot clash with libc; NOT applied to the test
    $cc -O1 -g -fno-builtin -w $san -include tests/host/string/rename.h -Ikernel/include \
        -c "$SRC" -o "$T/ax.o"
    # the test: real libc, no rename
    $cc -O1 -g -Wall -Wextra $san -c tests/host/string/test_string.c -o "$T/test.o"
    $cc $san "$T/test.o" "$T/ax.o" -o "$T/t"
    # second, independent test (from W08), also against real libc
    $cc -O1 -g $san -fno-builtin -w -c tests/host/string/ref_string.c -o "$T/ref.o"
    $cc $san "$T/ref.o" "$T/ax.o" -o "$T/r"
    echo "== $cc ${san:-plain}"
    "$T/t"
    "$T/r"
    ran=$((ran+1))
  done
done
[ "$ran" -gt 0 ] || { echo "no host compiler ran"; exit 1; }
# the kernel build is always checked (clang only)
KF="--target=x86_64-unknown-none-elf -ffreestanding -fno-stack-protector -mno-red-zone -mno-sse -mno-mmx -mcmodel=kernel -Wall -Wextra -Werror -Ikernel/include"
for O in -O0 -O2 -O3 -Os; do
  clang $KF $O -c "$SRC" -o "$T/k.o"
  if llvm-objdump -dr "$T/k.o" | grep -Eq 'call|R_X86_64_(PLT32|PC32|PLT)'; then
    echo "FAIL: call/reloc found in kernel build at $O"; exit 1
  fi
  echo "kernel build $O: ok, no calls"
done
