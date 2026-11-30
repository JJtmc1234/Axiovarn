#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test: kernel/mm/uvm.c (brk/mmap/munmap bookkeeping) against a fake map backend. Not QEMU-verified.
set -e
cd "$(dirname "$0")/../../.."
C=${AX_TMP:-${AX_CACHE:-$HOME/.cache/axiovarn/uvm}}
CC=${CC:-clang}
command -v "$CC" >/dev/null 2>&1 || { echo "uvm host test: no C compiler ($CC)"; exit 77; }
mkdir -p "$C"; T=$(mktemp -d "$C/uvm.XXXXXX"); trap 'rm -rf "$T"' EXIT
"$CC" -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -DAX_HOST_TEST -Ikernel/include \
  -include tests/host/nocore.h tests/host/uvm/test_uvm.c kernel/mm/uvm.c -o "$T/t"
"$T/t"
"$CC" -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -DAX_HOST_TEST -Ikernel/include \
  -include tests/host/nocore.h tests/host/uvm/test_uvm_hostile.c kernel/mm/uvm.c -o "$T/h"
"$T/h"
