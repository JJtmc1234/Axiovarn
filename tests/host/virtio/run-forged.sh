#!/bin/sh
# SPDX-License-Identifier: MIT
# Host tests (HOST-TESTED, never QEMU) of virtqueue.c with forged device input.
# Private scratch under ${AX_CACHE:-$HOME/.cache/axiovarn/t032}; only that dir is removed.
ulimit -c 0
export ASAN_OPTIONS=abort_on_error=0:handle_abort=0:exitcode=1:disable_coredump=1
export UBSAN_OPTIONS=halt_on_error=1:exitcode=1
cd "$(dirname "$0")/../../.." || exit 2
base=${AX_CACHE:-$HOME/.cache/axiovarn/t032}
mkdir -p "$base" || exit 2
T=$(mktemp -d "$base/vqforged.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT
CC=${CC:-clang}
H=tests/host/virtio
# -Wno-unused-function: none expected; no sanitizer leak check (poisoned queues leak by design).
export ASAN_OPTIONS="$ASAN_OPTIONS:detect_leaks=0"
$CC -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -Ikernel/include -Itests/host/virtio -Ikernel/drivers/virtio $H/test_vq_forged.c $H/fake_vdev.c $H/stubs.c kernel/drivers/virtio/virtqueue.c \
    kernel/mm/dma.c tests/host/dma/fake_phys.c -o "$T/vqf" || { echo "AXV-TEST vq_forged: FAIL (build)"; exit 1; }
"$T/vqf"
