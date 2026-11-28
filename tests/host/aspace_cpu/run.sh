#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test: per-CPU active address space (real kernel/mm/aspace.c + pte.c, fake PMM/CR3/CPU). Not QEMU-verified.
set -e
cd "$(dirname "$0")/../../.."
C=${AX_TMP:-${AX_CACHE:-$HOME/.cache/axiovarn/aspace_cpu}}
CC=${CC:-clang}
command -v "$CC" >/dev/null 2>&1 || { echo "aspace_cpu host test: no C compiler ($CC)"; exit 77; }
mkdir -p "$C"; T=$(mktemp -d "$C/aspace_cpu.XXXXXX"); trap 'rm -rf "$T"' EXIT; export TMPDIR="$T"
"$CC" -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -DAX_HOST_TEST -Ikernel/include \
  tests/host/aspace_cpu/test_aspace_cpu.c kernel/mm/aspace.c kernel/mm/pte.c -o "$T/t"
"$T/t"
