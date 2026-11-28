#!/bin/sh
# SPDX-License-Identifier: MIT
# Randomized alloc/free test for kernel/mm/dma.c on W07's fake PMM, with ASan+UBSan.
# Usage: sh tests/host/dma/run-fuzz.sh [steps] (from repo root). Scratch: private mktemp dir under ~/.cache/axiovarn/t023 (override AX_CACHE), removed on exit. Never /tmp.
set -e
ulimit -c 0   # never leave core dumps / trigger crash notifications
# Sanitizers: report and exit with status 1, never abort() or raise a signal.
export ASAN_OPTIONS=abort_on_error=0:handle_abort=0:halt_on_error=1:exitcode=1:disable_coredump=1
export UBSAN_OPTIONS=halt_on_error=1:abort_on_error=0:exitcode=1:print_stacktrace=1
steps=${1:-200000}
base=${AX_CACHE:-$HOME/.cache/axiovarn/t023}; mkdir -p "$base"; out=$(mktemp -d -p "$base" fuzz.XXXXXX); trap 'rm -rf "$out"' EXIT
cc -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
   -DAX_HOST_TEST -Ikernel/include -Itests/host/dma -Ikernel/mm \
   kernel/mm/dma.c tests/host/dma/fake_phys.c tests/host/dma/fuzz_alloc_free.c -o "$out/fuzz_alloc_free"
echo "AXV-TEST BEGIN dma-fuzz"
for seed in 1 2 3 4 5; do "$out/fuzz_alloc_free" "$steps" "$seed" || { echo "AXV-TEST END dma-fuzz FAIL seed=$seed"; exit 1; }; done
echo "AXV-TEST END dma-fuzz PASS"
