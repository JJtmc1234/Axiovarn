#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test of kernel/mm/dma.c against W07's fake physical allocator (ASan+UBSan).
# Label: host-tested, not run in QEMU. Scratch under ~/.cache/axiovarn/L11-W08/.
# Usage: run_alloc.sh [fake_phys.c ...]   (default: tests/host/dma/fake_phys.c)
set -e
# No core dumps: failures must exit with a status, never die on a signal.
ulimit -c 0
export ASAN_OPTIONS=abort_on_error=0:handle_abort=0:exitcode=1:disable_coredump=1
export UBSAN_OPTIONS=halt_on_error=1:exitcode=1
cd "$(dirname "$0")/../../.."
dir=${AXV_CACHE:-$HOME/.cache/axiovarn/L11-W08}
mkdir -p "$dir"
out=$(mktemp -p "$dir" dma_alloc.XXXXXX)
trap 'rm -f "$out"' EXIT
fake=${*:-tests/host/dma/fake_phys.c}
${CC:-gcc} -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined \
    -fno-sanitize-recover=undefined -Ikernel/include -Ikernel/mm \
    -o "$out" tests/host/dma/test_dma_alloc.c kernel/mm/dma.c $fake
"$out"
