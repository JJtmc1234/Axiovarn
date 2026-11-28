#!/bin/sh
# SPDX-License-Identifier: MIT
# Host comparison test + kernel-flags build of kernel/lib/string.c.
# Scratch goes under ~/.cache/axiovarn/L06-W05/ (not /tmp) and is deleted on exit.
set -e
cd "$(dirname "$0")/../../.."
C=${AX_CACHE:-$HOME/.cache/axiovarn/L06-W05}
mkdir -p "$C"
T=$(mktemp -d "$C/string.XXXXXX"); trap 'rm -rf "$T"' EXIT
${CC:-clang} -O2 -Wall -Wextra -fno-builtin -include tests/host/string/rename.h -Ikernel/include \
  tests/host/string/test_string.c kernel/lib/string.c -o "$T/t"
"$T/t"
KF="--target=x86_64-unknown-none-elf -ffreestanding -fno-stack-protector -mno-red-zone -mno-sse -mno-mmx -mcmodel=kernel -Wall -Wextra -Werror -Ikernel/include"
for O in -O0 -O2 -O3 -Os; do
  ${CC:-clang} $KF $O -c kernel/lib/string.c -o "$T/k.o"
  # no calls or relocations at all => no function can call memcpy/memset (or itself)
  if llvm-objdump -dr "$T/k.o" | grep -Eq 'call|R_X86_64_(PLT32|PC32|PLT)'; then
    echo "FAIL: call/reloc found in kernel build at $O"; exit 1
  fi
  echo "kernel build $O: ok, no calls"
done
