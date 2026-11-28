#!/bin/sh
# Host unit test of kernel/syscall (dispatcher, usercopy, handlers) with ASan+UBSan. Owner: L05-W10.
# Scratch under ~/.cache/axiovarn/L05-W10/ (not /tmp), deleted on exit. Output uses AXV-TEST markers; exit 0 only if fail=0.
set -e
cd "$(dirname "$0")/../../.."
C=${AX_CACHE:-$HOME/.cache/axiovarn/L05-W10}
mkdir -p "$C"
T=$(mktemp -d "$C/syscall.XXXXXX"); trap 'rm -rf "$T"' EXIT
${CC:-clang} -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Ikernel/include \
  tests/host/syscall/syscall_test.c kernel/syscall/dispatch.c kernel/syscall/usercopy.c kernel/syscall/handlers.c -o "$T/t"
"$T/t"
