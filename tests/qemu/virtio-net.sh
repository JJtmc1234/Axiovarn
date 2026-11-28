#!/bin/sh
# SPDX-License-Identifier: MIT
# QEMU test: virtio-net probe, MAC and ARP round trip to the user-net gateway (T032, L11-W08).
#   tests/qemu/virtio-net.sh                  positive run: pass = QEMU exit 33 AND checker PASS
#   tests/qemu/virtio-net.sh --no-device      negative control 1: no virtio-net device. Control passes only if the
#                                             log says "probe ENODEV", QEMU exits 35 and the checker FAILs.
#   tests/qemu/virtio-net.sh --selftest-checker   negative control 2 and friends, NO QEMU: runs the log checker over
#                                             SYNTHETIC logs (good, END stripped, FAIL line, SKIP, missing case).
# Exit: 0 pass / control satisfied, 1 fail, 77 skip (prerequisite missing: never a pass).
#
# STATUS: the QEMU modes are UNRUN until (a) W06's ax/virtio.h and the virtio core/driver sources exist in this
# tree and (b) scripts/run-qemu.sh accepts a user netdev (today it REFUSES -netdev; L06's file, see below).
# Needs clang, ld.lld, xorriso, limine, qemu (KVM), OVMF. QEMU always -display none with a serial log, stopped
# only by SIGTERM then SIGKILL (timeout -s TERM -k 5), never a core-dumping signal. Scratch is a private mktemp -d
# under ${AX_CACHE:-$HOME/.cache/axiovarn/t032}; only that directory is removed (on pass or control success).
# Kernel build: --wrap=kmain overlay (same as tests/qemu/dma.sh), -DAX_VIRTIO_SELFTEST=1. Evidence only: the real
# kmain hook is L06's (T043). Never combine with -DAX_DMA_SELFTEST. Host fake-device results are NOT QEMU results.
#
# NETDEV: with only `-device virtio-net-pci`, QEMU 11.1 wires the DEFAULT user net to an implicit e1000e NIC and the
# virtio NIC has NO backend (checked with `info network`), so an ARP reply could never arrive. The run needs
#   -nic none -netdev user,id=n0,restrict=on -device virtio-net-pci,netdev=n0,mac=52:54:00:12:34:56,disable-legacy=on
# (modern-only: the default q35 virtio-net-pci is transitional 1af4:1000, which the modern-only driver rejects)
# run-qemu.sh must whitelist -netdev/-nic for that. Until then this script reports SKIP, it does not fake anything.
set -u
cd "$(dirname "$0")/../.." || exit 1
MODE=run
case ${1:-} in
  "") ;;
  --no-device) MODE=nodev;;
  --selftest-checker) MODE=checker;;
  *) echo "usage: $0 [--no-device|--selftest-checker]" >&2; exit 64;;
esac
CACHE=${AX_CACHE:-$HOME/.cache/axiovarn/t032}
mkdir -p "$CACHE" || exit 1
used=$(du -sk "$CACHE" | cut -f1)
[ "$used" -lt 5242880 ] || { echo "scratch $CACHE over 5 GB, clean it first" >&2; exit 70; }
B=$(mktemp -d -p "$CACHE" vnet.XXXXXX) || exit 1
cleanup_ok() { rm -rf "$B"; }
M=tests/qemu/virtio-net-markers.sh
MAC=52:54:00:12:34:56

# ---- checker controls, no QEMU ----
if [ "$MODE" = checker ]; then
  good="$B/good.log"
  req=$(sh "$M" --required)
  n=$(echo $req | wc -w)
  { echo "AXV-TEST BEGIN virtio-net"
    for c in $req; do echo "AXV-TEST PASS virtio-net.$c"; done
    echo "AXV-TEST END virtio-net pass=$n fail=0 skip=0"; } >"$good"
  bad=0
  expect() { # name want-rc log
    sh "$M" "$3" >"$B/out" 2>&1; got=$?
    if [ "$got" = "$2" ]; then echo "ok   checker control: $1 -> rc $got"; else echo "BAD  checker control: $1 -> rc $got, wanted $2"; sed 's/^/     /' "$B/out"; bad=1; fi
  }
  expect "synthetic good log" 0 "$good"
  grep -av '^AXV-TEST END' "$good" >"$B/noend.log"; expect "END marker stripped" 1 "$B/noend.log"
  grep -av '^AXV-TEST BEGIN' "$good" >"$B/nobegin.log"; expect "BEGIN marker stripped" 1 "$B/nobegin.log"
  { cat "$good"; echo "AXV-TEST FAIL virtio-net.arp.reply-received no reply"; } >"$B/withfail.log"; expect "FAIL line present" 1 "$B/withfail.log"
  grep -av 'arp.reply-received' "$good" >"$B/noreply.log"; expect "required case missing (arp reply)" 1 "$B/noreply.log"
  sed "s/pass=$n fail=0 skip=0/pass=$((n-1)) fail=1 skip=0/" "$good" >"$B/endfail.log"; expect "END says fail=1" 1 "$B/endfail.log"
  { grep -av '^AXV-TEST END' "$good"; echo "AXV-TEST SKIP virtio-net.x reason"; echo "AXV-TEST END virtio-net pass=$n fail=0 skip=1"; } >"$B/skip.log"; expect "SKIP line present" 77 "$B/skip.log"
  printf 'AXV-TEST BEGIN virtio-net\nAXV-TEST FAIL virtio-net.probe ENODEV: no virtio-net PCI device (1af4:1041)\nAXV-TEST END virtio-net pass=6 fail=1 skip=0\n' >"$B/enodev.log"
  expect "no-device log (ENODEV)" 1 "$B/enodev.log"
  expect "unreadable log" 1 "$B/does-not-exist.log"
  echo "(all logs above are SYNTHETIC; this proves the checker, not the kernel)"
  [ "$bad" = 0 ] && { cleanup_ok; exit 0; }
  echo "scratch kept: $B"; exit 1
fi

# ---- QEMU modes ----
for f in kernel/include/ax/virtio.h kernel/drivers/virtio/virtio_selftest.c kernel/drivers/virtio/virtio_pci.c kernel/drivers/virtio/virtqueue.c; do
  [ -f "$f" ] || { echo "AXV-TEST SKIP virtio-net.prereq-missing ($f not in this tree yet; test is unrun)"; cleanup_ok; exit 77; }
done
make -s -f kernel/Makefile.inc BUILD="$B" CFLAGS="-DAX_VIRTIO_SELFTEST=1" LDFLAGS=--wrap=kmain "$B/kernel.elf" \
  || { echo "AXV-TEST FAIL virtio-net.build (kernel build failed; scratch $B)"; exit 1; }
BUILD="$B" KERNEL="$B/kernel.elf" OUT="$B/axiovarn.iso" BOOT_TIMEOUT=0 scripts/mkiso.sh >"$B/mkiso.log" 2>&1 \
  || { echo "mkiso failed, see $B/mkiso.log" >&2; exit 1; }

if [ "$MODE" = nodev ]; then NETARGS="-nic none"; else
  NETARGS="-nic none -netdev user,id=n0,restrict=on -device virtio-net-pci,netdev=n0,mac=$MAC,disable-legacy=on"
fi
rc=0
# shellcheck disable=SC2086
BUILD="$B" ISO="$B/axiovarn.iso" timeout -s TERM -k 5 90 scripts/run-qemu.sh --headless --serial-file "$B/serial.log" \
  ${NETARGS:+--} $NETARGS >"$B/qemu.out" 2>"$B/qemu.err" || rc=$?
if grep -aq 'refused extra QEMU argument\|refused -device' "$B/qemu.err" 2>/dev/null; then
  echo "AXV-TEST SKIP virtio-net.qemu-netdev (scripts/run-qemu.sh refuses the netdev arguments; L06 must whitelist them; unrun)"
  sed 's/^/  /' "$B/qemu.err" | head -3; cleanup_ok; exit 77
fi
[ -f "$B/serial.log" ] || { echo "AXV-TEST FAIL virtio-net.no-serial-log (rc=$rc; scratch $B)"; exit 1; }
grep -a 'AXV-TEST\|^virtio-net:' "$B/serial.log" | sed 's/\x1b\[[0-9;?]*[a-zA-Z]//g'
echo "qemu exit code: $rc (33 = pass, 35 = guest fail); log: $B/serial.log"
sh "$M" "$B/serial.log" >"$B/checker.out" 2>&1; crc=$?
sed 's/^/checker: /' "$B/checker.out"

if [ "$MODE" = nodev ]; then
  # Control: it must FAIL honestly. Satisfied only if all three hold.
  ok=1
  grep -aq 'probe ENODEV' "$B/serial.log" || { echo "CONTROL BAD: log does not say 'probe ENODEV'"; ok=0; }
  [ "$rc" = 35 ] || { echo "CONTROL BAD: qemu exit $rc, wanted 35 (guest fail)"; ok=0; }
  [ "$crc" = 1 ] || { echo "CONTROL BAD: checker rc $crc, wanted 1 (FAIL)"; ok=0; }
  [ "$ok" = 1 ] && { echo "CONTROL OK: no device -> probe ENODEV, qemu 35, checker FAIL"; cleanup_ok; exit 0; }
  echo "scratch kept: $B"; exit 1
fi
if [ "$rc" = 33 ] && [ "$crc" = 0 ]; then cleanup_ok; exit 0; fi
echo "scratch kept: $B"; exit 1
