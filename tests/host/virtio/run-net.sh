#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test of the virtio-net driver (T032) against a mock virtio layer. Label: HOST-TESTED, not QEMU.
# Usage: sh tests/host/virtio/run-net.sh   (from anywhere). Env overrides:
#   VNET_C        driver source        (default kernel/drivers/virtio/virtio_net.c)
#   EXTRA_INC     extra include dir    (for ax/virtio.h, ax/virtio_net.h not yet on this branch)
#   AX_CACHE      scratch base         (default ~/.cache/axiovarn/t032); a private mktemp dir below it is
#                 created and ONLY that dir is removed on exit.
#   AX_NET_MUTANTS=0  skip the mutation controls.
#   RING=1        run the same suite over the REAL split ring (kernel/drivers/virtio/virtqueue.c) with W04's
#                 fake_vdev as the device instead of the FIFO mock. Needs virtqueue.c, virtqueue.h, fake_vdev.c, stubs.c.
# Exit 0 only if every check passed and the inputs were found.
ulimit -c 0
export ASAN_OPTIONS=abort_on_error=0:handle_abort=0:exitcode=1:disable_coredump=1
export UBSAN_OPTIONS=halt_on_error=1:exitcode=1
cd "$(dirname "$0")/../../.." || exit 2
base=${AX_CACHE:-$HOME/.cache/axiovarn/t032}
mkdir -p "$base" || exit 2
T=$(mktemp -d -p "$base" vnet.XXXXXX) || exit 2
trap 'rm -rf "$T"' EXIT
CC=${CC:-cc}
export TMPDIR="$T"
drv=${VNET_C:-kernel/drivers/virtio/virtio_net.c}
inc="-Ikernel/include ${EXTRA_INC:+-I$EXTRA_INC} -Itests/host/dma -Itests/host/virtio/net"
if [ ! -f "$drv" ]; then echo "AXV-TEST FAIL virtio-net.input (driver $drv not found)"; exit 2; fi
if [ ! -f kernel/include/ax/virtio.h ] && [ -z "$EXTRA_INC" ]; then
	echo "AXV-TEST FAIL virtio-net.input (ax/virtio.h not on this branch; set EXTRA_INC)"; exit 2; fi
ringsrc=""; ringinc=""; ringdef=""
if [ "${RING:-0}" = 1 ]; then
	for f in kernel/drivers/virtio/virtqueue.c kernel/drivers/virtio/virtqueue.h tests/host/virtio/fake_vdev.c tests/host/virtio/stubs.c; do
		[ -f "$f" ] || { echo "AXV-TEST FAIL virtio-net.input (RING=1 needs $f)"; exit 2; }; done
	ringsrc="kernel/drivers/virtio/virtqueue.c tests/host/virtio/fake_vdev.c tests/host/virtio/stubs.c"
	ringinc="-Ikernel/drivers/virtio -Itests/host/virtio"; ringdef="-DMOCK_RING"
	echo "AXV-TEST NOTE virtio-net mode=real-ring (virtqueue.c + fake_vdev); transport still mocked"
fi
CFLAGS="-std=gnu11 -O1 -g -Wall -Wextra -DAX_HOST_TEST -fsanitize=address,undefined -fno-sanitize-recover=undefined"
build() {  # driver-source output
	$CC $CFLAGS $ringdef $inc $ringinc -o "$2" tests/host/virtio/net/test_virtio_net.c tests/host/virtio/net/mock_virtio.c \
	    tests/host/dma/fake_phys.c kernel/mm/dma.c kernel/mm/addr.c $ringsrc "$1" 2>"$T/build.log" || { cat "$T/build.log"; return 1; }
}
build "$drv" "$T/vnet" || { echo "AXV-TEST FAIL virtio-net.build"; exit 1; }
echo "AXV-TEST BEGIN virtio-net"
"$T/vnet" > "$T/out.txt" 2>"$T/err.txt"; rc=$?
cat "$T/out.txt"; [ -s "$T/err.txt" ] && head -40 "$T/err.txt"
[ "$rc" -eq 0 ] || { echo "AXV-TEST FAIL virtio-net.suite (exit $rc)"; exit 1; }

# Mutation controls: each mutant of the driver MUST make the suite fail, else the tests do not bite.
[ "${AX_NET_MUTANTS:-1}" = 0 ] && exit 0
ran=0; bad=0
mutant() {  # name  sed-expression
	if ! sed "$2" "$drv" > "$T/m.c" || cmp -s "$drv" "$T/m.c"; then
		echo "AXV-TEST SKIP virtio-net.mutant.$1 (pattern not found in $drv)"; return; fi
	ran=$((ran+1))
	if build "$T/m.c" "$T/m" >/dev/null 2>&1 && "$T/m" >/dev/null 2>&1; then
		echo "AXV-TEST FAIL virtio-net.mutant.$1 (suite still passed: test does not bite)"; bad=$((bad+1))
	else echo "AXV-TEST PASS virtio-net.mutant.$1 (suite fails as it must)"; fi
}
mutant max-frame-off-by-one 's/len > AX_VNET_MAX_FRAME/len > AX_VNET_MAX_FRAME + 1/'
mutant min-frame-off-by-one 's/len < AX_VNET_MIN_FRAME/len < AX_VNET_MIN_FRAME - 1/'
mutant header-not-zeroed    's/vnet_zero(v->tx_buf, AX_VNET_HDR_LEN);.*//'
mutant header-offset        's/v->tx_buf + AX_VNET_HDR_LEN, frame/v->tx_buf + AX_VNET_HDR_LEN - 1, frame/'
mutant rx-len-unchecked     's/wl < AX_VNET_HDR_LEN + AX_VNET_MIN_FRAME || wl > AX_VNET_BUF_LEN ||/0 ||/'
mutant rx-no-repost         's/if (vnet_post(v, s) != 0)/if (1)/'
mutant rx-cookie-unchecked  's/if (c == (void \*)&cand->ck\[cand->gen & 3u\] && cand->posted)/if (c == (void *)&cand->ck[0] || cand->posted)/'
mutant rx-stale-cookie-gen  's/c == (void \*)&cand->ck\[cand->gen & 3u\] && cand->posted/(void *)cand->ck != 0 && cand->posted/'
mutant teardown-leaks-rx    's/ax_dma_free(v->rx_pool, [^;]*;/(void)0;/'
mutant teardown-leaks-tx    's/ax_dma_free(v->tx_buf, [^;]*;/(void)0;/'
mutant tx-timeout-ignored   's/return -AX_ETIMEDOUT;/return 0;/'
mutant no-timeout-count     's/v->st.tx_timeouts++;//'
mutant no-rx-bytes          's/v->st.rx_bytes += flen;//'
echo "AXV-TEST SUMMARY virtio-net-mutants ran=$ran undetected=$bad"
[ "$bad" -eq 0 ]
