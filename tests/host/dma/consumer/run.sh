#!/bin/sh
# SPDX-License-Identifier: MIT
# Host build+run of the virtio-blk consumer check against the REAL kernel/mm/dma.c + fake PMM. Run from the repo root.
# Sanitizers off by default (set SAN=1); core dumps disabled. Scratch: private mktemp dir under ~/.cache/axiovarn/t023, removed on exit. Exit code is the test's exit code.
set -e
base=${AX_CACHE:-$HOME/.cache/axiovarn/t023}; mkdir -p "$base"; out=$(mktemp -d -p "$base" vbc.XXXXXX); trap 'rm -rf "$out"' EXIT
d=tests/host/dma
${CC:-gcc} -std=gnu11 -Wall -Wextra -Werror -O1 -g ${SAN:+-fsanitize=address,undefined} -DAX_HOST_TEST \
  -Ikernel/include -I$d kernel/mm/dma.c kernel/mm/addr.c $d/fake_phys.c $d/consumer/virtio_blk_consumer.c \
  -o "$out/vbc" -fno-pie -no-pie
(ulimit -c 0; ASAN_OPTIONS=abort_on_error=0:disable_coredump=1 UBSAN_OPTIONS=abort_on_error=0 "$out/vbc")
