#!/bin/bash
# SPDX-License-Identifier: MIT
# QEMU test (T042 follow-up, L04-W03; depends on agent/L06-rng-first eb94c979): the first MMIO (LAPIC) VA differs from boot to boot.
#   tests/qemu/mmio-rand.sh [N]     N boots per accelerator (default 20), KVM then TCG, 4 in parallel
# Builds two test ISOs (-DAX_BOOT_TEST=1 -DAX_MMIO_RAND_PROBE=1): RANDOM (default) and CONTROL (-DAX_MMIO_NO_RAND=1, offset pinned to 0).
# Pass: every accelerator shows >1 distinct first_va in the RANDOM build, exactly 1 in the CONTROL build, every boot printed the line.
# Loud failure (exit 1): RANDOM build with all N values equal, or CONTROL build with more than one value (the harness cannot tell fixed from random).
# Everything lives in one private `mktemp -d` under ~/.cache/axiovarn (override parent with AX_TMP), removed on exit. Never /tmp.
# "Host-run QEMU", UNVERIFIED on real hardware. The VA is printed only by the test-only probe, never in a normal build.
set -u
cd "$(dirname "$0")/../.." || exit 2
N=${1:-20}
ROOT=${AX_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$ROOT" || exit 2
T=$(mktemp -d "$ROOT/mmio-rand.XXXXXX") || exit 2
trap 'rm -rf "${T:?}"' EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
export TMPDIR="$T"
build() { # name extra-cflags
  B="$T/b-$1"; mkdir -p "$B"
  make defconfig BUILD="$B" CONFIG="$B/.config" >/dev/null 2>&1 || return 1
  make iso BUILD="$B" CONFIG="$B/.config" -j8 CFLAGS="-DAX_BOOT_TEST=1 -DAX_MMIO_RAND_PROBE=1 $2" >"$T/build-$1.log" 2>&1 || { tail -5 "$T/build-$1.log"; return 1; }
}
boot() { # name accel idx
  R="$T/r-$1-$2-$3"; mkdir -p "$R"
  tests/boot/axv-test --image "$T/b-$1/axiovarn.iso" --name "$1-$2-$3" --timeout 150 --expect-suite boot --accel "$2" --firmware uefi \
    --memory 256M --smp 1 --run-dir "$R" >"$T/o-$1-$2-$3" 2>&1
  d=$(ls -d "$R"/*/ 2>/dev/null | head -1)
  [ -n "$d" ] && grep -a -o 'mmio_rand first_va=0x[0-9a-f]* rng=[0-9]' "$d/serial.log" | head -1 | tr -d '\r' >"$T/v-$1-$2-$3"
}
build rand "" || { echo "FAIL: build rand"; exit 1; }
build ctrl "-DAX_MMIO_NO_RAND=1" || { echo "FAIL: build ctrl"; exit 1; }
rc=0
for acc in kvm tcg; do
  for b in rand ctrl; do
    i=0
    while [ $i -lt "$N" ]; do
      boot $b $acc $i &
      i=$((i+1)); [ $((i % 4)) -eq 0 ] && wait
    done; wait
    got=$(cat "$T"/v-$b-$acc-* 2>/dev/null | wc -l)
    uniq_n=$(cat "$T"/v-$b-$acc-* 2>/dev/null | sed 's/ rng=.*//' | sort -u | wc -l)
    unseeded=$(cat "$T"/v-$b-$acc-* 2>/dev/null | grep -vc 'rng=2')
    echo "mmio-rand $b $acc: boots=$N lines=$got distinct=$uniq_n not_fully_seeded=$unseeded"
    if [ "$got" -ne "$N" ]; then echo "FAIL: $b $acc: only $got of $N boots printed the probe line"; rc=1; fi
    if [ "$b" = rand ] && [ "$uniq_n" -le 1 ]; then echo "LOUD FAIL: $acc RANDOM build: all $N values equal (start offset not randomised)"; rc=1; fi
    if [ "$b" = ctrl ] && [ "$uniq_n" -ne 1 ]; then echo "LOUD FAIL: $acc CONTROL build shows $uniq_n values, expected exactly 1 (harness or pin broken)"; rc=1; fi
  done
done
[ $rc -eq 0 ] && echo "AXV-TEST PASS mmio_rand.distinct_vas" || echo "AXV-TEST FAIL mmio_rand.distinct_vas"
exit $rc
