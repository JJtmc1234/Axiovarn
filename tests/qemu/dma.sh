#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU test: DMA allocator, address translation, barriers, delay (T023, L11-W10).
#   tests/qemu/dma.sh     pass = QEMU exit code 33 (isa-debug-exit 0x10) and no AXV-TEST FAIL
# Follows tests/qemu/sched.sh. STATUS: UNRUN until L04's mm (ax/pmm.h, ax/paging.h, ax/mm.h) and the
# T023 headers/sources are on main. Needs clang, ld.lld, xorriso, limine, qemu, OVMF.
# QEMU always runs -display none with a serial log (scripts/run-qemu.sh). Stopped only by SIGTERM,
# then SIGKILL if it ignores it (timeout -s TERM -k 5); never a core-dumping signal.
# MODES: this script uses the --wrap=kmain mode (its own __wrap_kmain and mm_bringup, mm suite only). That mode
# must NEVER be combined with the arch_init hooks (-DAX_DMA_SELFTEST=1 in a build that also has the
# arch_init-dma-selftest.patch applied): mm would come up twice and the wrap path exits before arch_init runs.
# The dma-timing suite is NOT run here. It needs the arch_init hook path with BOTH -DAX_DMA_SELFTEST=1 and
# -DAX_ARCH_ENABLE_INTERRUPTS=1; with interrupts off it prints no markers at all (hence the marker check below).
# Scratch lives under ~/.cache/axiovarn/L11-W10 (not /tmp, not build/). Kept on failure, removed on pass.
set -eu
cd "$(dirname "$0")/../.."
ROOT=$(pwd)
CACHE="$HOME/.cache/axiovarn/L11-W10"
mkdir -p "$CACHE"
# Cap: refuse to start if scratch already holds more than 5 GB.
used=$(du -sk "$CACHE" | cut -f1)
[ "$used" -lt 5242880 ] || { echo "scratch $CACHE over 5 GB, clean it first" >&2; exit 70; }
B=$(mktemp -d -p "$CACHE" dma.XXXXXX)
for f in kernel/include/ax/dma.h kernel/include/ax/barrier.h kernel/include/ax/delay.h kernel/include/ax/pmm.h kernel/mm/dma_selftest.c; do
  [ -f "$f" ] || { echo "AXV-TEST SKIP dma.prereq-missing ($f not in this tree yet; test is unrun)"; rm -rf "$B"; exit 77; }
done
make -s -f kernel/Makefile.inc BUILD="$B" CFLAGS="-DAX_DMA_SELFTEST=1" LDFLAGS=--wrap=kmain "$B/kernel.elf"
BUILD="$B" KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" BOOT_TIMEOUT=0 scripts/mkiso.sh >"$B/mkiso.log" 2>&1 \
  || { echo "mkiso failed, see $B/mkiso.log" >&2; exit 1; }
rc=0
BUILD="$B" ISO="$B/axiovarn.iso" timeout -s TERM -k 5 90 scripts/run-qemu.sh --headless --serial-file "$B/serial.log" 2>/dev/null || rc=$?
grep -a 'AXV-TEST\|^  (' "$B/serial.log" | sed 's/\x1b\[[0-9;?]*[a-zA-Z]//g' || true
echo "qemu exit code: $rc (33 = pass); log: $B/serial.log"
# Every expected suite must have both its BEGIN and END marker, else FAIL (never a silent pass).
EXPECT_SUITES="dma"
sh tests/qemu/dma-markers.sh "$B/serial.log" $EXPECT_SUITES || { echo "(rc=$rc)"; exit 1; }
# Guest that faults or hangs before END dies silently (triple fault or timeout): say so from the runner.
grep -aq 'AXV-TEST END dma ' "$B/serial.log" || { echo "AXV-TEST FAIL dma.no-end-marker (guest died, reset or hung; rc=$rc)"; exit 1; }
if [ "$rc" = 33 ] && ! grep -aq 'AXV-TEST FAIL' "$B/serial.log"; then rm -rf "$B"; exit 0; fi
exit 1
