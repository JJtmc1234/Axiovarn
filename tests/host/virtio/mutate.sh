#!/bin/sh
# SPDX-License-Identifier: MIT
# Mutation check of tests/host/virtio/test_virtqueue.c (+ test_vq_forged.c). HOST-TESTED, not QEMU.
# Each mutant is made in a PRIVATE COPY of virtqueue.c under a mktemp dir; the repo file is never edited.
# Expected results: M1-M4 must be CAUGHT. M5-M6 (store/barrier ordering) are NOT host-testable here
# because the fake device runs synchronously on one thread and x86 TSO never reorders these stores;
# they are listed as NOT CAUGHT (expected), not as failures.
ulimit -c 0
export ASAN_OPTIONS=abort_on_error=0:handle_abort=0:exitcode=1:detect_leaks=0
export UBSAN_OPTIONS=halt_on_error=1:exitcode=1
cd "$(dirname "$0")/../../.." || exit 2
base=${AX_CACHE:-$HOME/.cache/axiovarn/t032}
mkdir -p "$base" || exit 2
T=$(mktemp -d "$base/mutate.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT
CC=${CC:-gcc}
H=tests/host/virtio
SRC=kernel/drivers/virtio/virtqueue.c
[ -f "$SRC" ] || { echo "AXV-TEST mutate: SKIP ($SRC missing)"; exit 0; }
F="-std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Ikernel/include -I$H -Ikernel/drivers/virtio -I$(dirname "$SRC")"

# runs all virtqueue test mains against file $1; prints nothing, returns 0 if every test passed
suite() {
	$CC $F $H/test_virtqueue.c $H/fake_vdev.c $H/stubs.c "$1" kernel/mm/dma.c tests/host/dma/fake_phys.c -o "$T/a" >"$T/a.log" 2>&1 || return 2
	"$T/a" >>"$T/a.log" 2>&1 || return 1
	$CC $F $H/test_vq_forged.c $H/fake_vdev.c $H/stubs.c "$1" kernel/mm/dma.c tests/host/dma/fake_phys.c -o "$T/b" >>"$T/a.log" 2>&1 || return 2
	"$T/b" >>"$T/a.log" 2>&1 || return 1
	return 0
}

suite "$SRC"; r=$?
[ $r -eq 0 ] || { echo "AXV-TEST mutate: FAIL baseline does not pass (rc=$r)"; sed 's/^/    /' "$T/a.log" | tail -15; exit 1; }
echo "AXV-TEST mutate: baseline PASS"

bad=0
# name, expected (caught|uncaught), python expression: s -> mutated source
mutant() {
	name=$1; want=$2; shift 2
	python3 -I - "$SRC" "$T/m.c" "$@" <<'PY' || { echo "AXV-TEST mutate: FAIL $name (mutation did not apply)"; bad=1; return; }
import sys
src, dst, old, new = sys.argv[1:5]
s = open(src).read()
if s.count(old) != 1:
    sys.exit(1)
open(dst, "w").write(s.replace(old, new))
PY
	suite "$T/m.c"; r=$?
	case $r in
	2) echo "AXV-TEST mutate: FAIL $name (mutant did not build)"; bad=1; return ;;
	1) got=caught ;;
	0) got=uncaught ;;
	esac
	if [ "$got" = "$want" ]; then echo "AXV-TEST mutate: PASS $name: $got (expected)"
	else echo "AXV-TEST mutate: FAIL $name: $got, expected $want"; bad=1; fi
}

mutant "M1 avail idx does not wrap at 65536"      caught   'vq->avail_shadow++;
    *vq->avail_idx = vq->avail_shadow;' 'vq->avail_shadow = (u16)((vq->avail_shadow + 1) % 60000u);
    *vq->avail_idx = vq->avail_shadow;'
mutant "M2 free-list push lost on get"             caught   '    vq->free_head = head;
    vq->num_free = (u16)(vq->num_free + n);' '    vq->num_free = (u16)(vq->num_free + n);'
mutant "M3 free count not restored on get"        caught   '    vq->num_free = (u16)(vq->num_free + n);
    vq->chain_len[head] = 0;' '    vq->chain_len[head] = 0;'
mutant "M4 NO_NOTIFY ignored"                      caught   'VQ_USED_F_NO_NOTIFY) {' 'VQ_USED_F_NO_NOTIFY && 0) {'
mutant "M5 avail idx stored before ring entry"     uncaught '    vq->avail_ring[vq->avail_shadow & vq->mask] = head;
    vq->ops->barrier(vq->ops->ctx, AX_VIRTIO_BARRIER_WRITE);         /* descriptors and ring slot before the index */
    vq->avail_shadow++;
    *vq->avail_idx = vq->avail_shadow;' '    vq->avail_shadow++;
    *vq->avail_idx = vq->avail_shadow;
    vq->avail_ring[(vq->avail_shadow - 1) & vq->mask] = head;
    vq->ops->barrier(vq->ops->ctx, AX_VIRTIO_BARRIER_WRITE);'
mutant "M6 write barrier before avail idx removed" uncaught '    vq->ops->barrier(vq->ops->ctx, AX_VIRTIO_BARRIER_WRITE);         /* descriptors and ring slot before the index */' '    /* barrier removed */'
exit $bad
