#!/bin/sh
# SPDX-License-Identifier: MIT
# percpu: static asserts + pure helpers (clang and gcc), plus a freestanding -Werror compile of percpu.c.
# Scratch: a private mktemp -d under $AX_TMP (default ~/.cache/axiovarn), removed on exit. Host-tested only.
cd "$(dirname "$0")/../../.." || exit 2
ROOT=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$ROOT" || exit 2
T=$(mktemp -d "$ROOT/percpu.XXXXXX") || exit 2; trap 'rm -rf "$T"' EXIT
F="-std=gnu11 -Wall -Wextra -Werror -Ikernel/include"
for CC in clang gcc; do for D in "" -DAX_SPIN_DEBUG; do F2="$F $D"
  $CC $F2 -O1 tests/host/percpu/test_percpu.c kernel/arch/x86_64/percpu.c -o "$T/t" && "$T/t" || exit 1
  $CC $F2 -ffreestanding -mno-red-zone -mno-sse -mno-mmx -mcmodel=kernel -fno-pic -fno-stack-protector -c kernel/arch/x86_64/percpu.c -o "$T/p.o" || exit 1
done; done
echo "percpu: pass"
