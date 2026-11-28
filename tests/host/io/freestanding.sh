#!/bin/sh
# SPDX-License-Identifier: MIT
# Builds kernel/include/ax/io.h with the real kernel flags (see kernel/Makefile.inc KCFLAGS_BASE)
# plus -Werror, proving it compiles freestanding. Compile-only; no link, no run. Not a MOCK test.
set -eu
root=$(cd "$(dirname "$0")/../../.." && pwd)
# Scratch: private mktemp dir under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, removed on exit. Never /tmp.
base=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$base"
out=$(mktemp -d "$base/io-fs.XXXXXX")
trap 'rm -rf "$out"' EXIT INT TERM
export TMPDIR="$out"
cd "$root"
clang --target=x86_64-unknown-none-elf -std=gnu11 -ffreestanding -fno-stack-protector -fno-pic -fno-pie \
  -fno-builtin -mno-red-zone -mno-sse -mno-mmx -mno-80387 -mcmodel=kernel -Wall -Wextra -Werror -O2 -g \
  -Ikernel/include -c tests/host/io/io_asm.c -o "$out/io_asm.o"
# header must also stand alone (include only io.h) and be clean at -O0 and -Os
for o in -O0 -Os; do
  clang --target=x86_64-unknown-none-elf -std=gnu11 -ffreestanding -mno-sse -mno-mmx -mno-80387 -mcmodel=kernel \
    -Wall -Wextra -Werror -pedantic-errors -Wno-gnu-statement-expression $o -Ikernel/include -c tests/host/io/io_asm.c -o "$out/x.o"
done
# no undefined symbols (no libc calls)
if nm -u "$out/io_asm.o" | grep -q .; then echo "FAIL: undefined symbols:"; nm -u "$out/io_asm.o"; exit 1; fi
echo "io.h freestanding build OK (kernel flags, -Werror; -O0/-Os; no undefined symbols)"
