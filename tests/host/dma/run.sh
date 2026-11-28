#!/bin/sh
# SPDX-License-Identifier: MIT
# Host checks for kernel/include/ax/barrier.h. Scratch under ~/.cache/axiovarn/L11-W04/.
cd "$(dirname "$0")/../../.." || exit 2
C=${AX_CACHE:-$HOME/.cache/axiovarn/L11-W04}
mkdir -p "$C" || exit 2
T=$(mktemp -d "$C/barrier.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT
ulimit -c 0
export ASAN_OPTIONS=abort_on_error=0:handle_abort=0:exitcode=1 UBSAN_OPTIONS=halt_on_error=1:exitcode=1
CC=${CC:-clang}
H=tests/host/dma/test_barrier.c
fail=0
step() { n=$1; shift; if "$@" >"$T/log" 2>&1; then echo "PASS  $n"; else echo "FAIL  $n"; sed 's/^/    /' "$T/log"; fail=1; fi; }
step "x86-64 compile+run ($CC)" sh -c "$CC -std=gnu11 -Wall -Wextra -Werror -Ikernel/include $H -o $T/t -lpthread && $T/t"
step "x86-64 freestanding syntax (clang none-elf)" clang --target=x86_64-unknown-none-elf -ffreestanding -std=gnu11 -Wall -Wextra -Werror -Ikernel/include -fsyntax-only -x c - <<'X'
#include <ax/barrier.h>
void f(void){ ax_barrier(); ax_mb(); ax_rmb(); ax_wmb(); }
X
step "i386 syntax (clang)" clang --target=i386-unknown-none-elf -ffreestanding -std=gnu11 -Wall -Werror -Ikernel/include -fsyntax-only -x c - <<'X'
#include <ax/barrier.h>
void f(void){ ax_barrier(); ax_mb(); ax_rmb(); ax_wmb(); }
X
step "fallback syntax (aarch64)" clang --target=aarch64-unknown-none-elf -ffreestanding -std=gnu11 -Wall -Werror -Ikernel/include -fsyntax-only -x c - <<'X'
#include <ax/barrier.h>
void f(void){ ax_barrier(); ax_mb(); ax_rmb(); ax_wmb(); }
X
exit $fail
