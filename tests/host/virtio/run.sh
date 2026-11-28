#!/bin/sh
# SPDX-License-Identifier: MIT
# Host tests for the virtio split ring. Label: HOST-TESTED, never QEMU.
# Private scratch under ${AX_CACHE:-$HOME/.cache/axiovarn/t032}; only that dir is removed.
ulimit -c 0
export ASAN_OPTIONS=abort_on_error=0:handle_abort=0:exitcode=1:disable_coredump=1
export UBSAN_OPTIONS=halt_on_error=1:exitcode=1
cd "$(dirname "$0")/../../.." || exit 2
base=${AX_CACHE:-$HOME/.cache/axiovarn/t032}
mkdir -p "$base" || exit 2
T=$(mktemp -d "$base/virtio.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT
CC=${CC:-gcc}
F="-std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -Ikernel/include -Itests/host/virtio -Ikernel/drivers/virtio"
H=tests/host/virtio
rc=0
if $CC $F $H/test_fake_vdev.c $H/fake_vdev.c tests/host/dma/fake_phys.c -o "$T/fake" && "$T/fake"; then :; else echo "AXV-TEST fake_vdev: FAIL (build or run)"; rc=1; fi
VQ=kernel/drivers/virtio/virtqueue.c
if [ -f "$VQ" ]; then
	if $CC $F $H/test_virtqueue.c $H/fake_vdev.c $H/stubs.c $VQ kernel/mm/dma.c tests/host/dma/fake_phys.c -o "$T/vq" && "$T/vq"; then :; else echo "AXV-TEST virtqueue: FAIL (build or run)"; rc=1; fi
else
	echo "AXV-TEST virtqueue: SKIP ($VQ not present yet; not a pass)"
	rc=${AXV_SKIP_IS_FAIL:+1}; rc=${rc:-$rc}
fi
exit ${rc:-0}
