#!/bin/sh
# SPDX-License-Identifier: MIT
# percpu: static asserts + pure helpers (clang and gcc), plus a freestanding -Werror compile of percpu.c.
# Scratch: ~/.cache/axiovarn/L04-W02/. Host-tested only.
cd "$(dirname "$0")/../../.." || exit 2
C=${AX_CACHE:-$HOME/.cache/axiovarn/L04-W02}; mkdir -p "$C" || exit 2
T=$(mktemp -d "$C/percpu.XXXXXX") || exit 2; trap 'rm -rf "$T"' EXIT
F="-std=gnu11 -Wall -Wextra -Werror -Ikernel/include"
for CC in clang gcc; do
  $CC $F -O1 tests/host/percpu/test_percpu.c -o "$T/t" && "$T/t" || exit 1
  $CC $F -ffreestanding -mno-red-zone -mno-sse -mno-mmx -mcmodel=kernel -fno-pic -fno-stack-protector -c kernel/arch/x86_64/percpu.c -o "$T/p.o" || exit 1
done
echo "percpu: pass"
