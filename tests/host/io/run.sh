#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK host test + assembly check for kernel/include/ax/io.h.
# Scratch: a private mktemp dir under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, removed on exit. Never /tmp.
set -eu
root=$(cd "$(dirname "$0")/../../.." && pwd)
base=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$base"
out=$(mktemp -d "$base/io.XXXXXX")
trap 'rm -rf "$out"' EXIT INT TERM
export TMPDIR="$out"   # compiler temp files stay out of /tmp (RAM)
cd "$root"
# Source check: each accessor keeps its volatile cast (8 of them) and the barrier macro is not empty.
# Codegen cannot tell volatile from the "memory" barrier (either alone keeps accesses), so check the source too.
n=$(grep -c '(\(const \)\{0,1\}volatile u\(8\|16\|32\|64\) \*)addr' kernel/include/ax/io.h)
[ "$n" -eq 8 ] || { echo "FAIL: expected 8 volatile accessor casts in io.h, found $n"; exit 1; }
grep -q 'define AX_IO_CBARRIER() __asm__ volatile("" ::: "memory")' kernel/include/ax/io.h || { echo "FAIL: compiler barrier macro changed"; exit 1; }
echo "ok   source: 8 volatile casts and compiler barrier present"
clang -std=gnu11 -O2 -Wall -Wextra -Werror -include tests/host/axnodump.h -Ikernel/include tests/host/io/io_test.c -o "$out/io_test"
"$out/io_test"
# Assembly check: each accessor must be exactly one mov of the right width (kernel flags).
clang --target=x86_64-unknown-none-elf -std=gnu11 -ffreestanding -fno-pic -fomit-frame-pointer -mno-red-zone -mno-sse -mno-mmx \
  -O2 -Ikernel/include -S -o "$out/asm.s" tests/host/io/io_asm.c
python3 -I tests/host/io/check_asm.py "$out/asm.s"
