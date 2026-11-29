#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# tests/boot/xhci-q35-run.sh - T031 slice B QEMU evidence runner: xHCI controller, ports, devices (L01-W09).
# usage: xhci-q35-run.sh MODE [ISO]       (ISO default: $AXV_ISO, else build/test/axiovarn.iso = `make test-iso`)
# Settings (memory, smp, firmware, timeout) come from tests/boot/xhci/xhci-q35.case.manual. Headless (-display none
# via run.sh), isa-debug-exit on (guest exit 33 = pass, 35 = fail, through the boot-test glue in kmain).
# Scratch: private mktemp -d under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}; the trap removes only that dir.
# AXV_LOG_OUT=file copies the serial log (+ file.cmdline). AXV_KEEP=1 keeps the dir.
# Env: AXV_XHCI_CPU (default unset = run.sh's -cpu host): run.sh --cpu value. On KVM with `-cpu host` OVMF places
#      the 64-bit BAR at ~56 TiB, above ax_mmio_map's 512 GiB limit, so the xhci driver cannot map BAR0 (observed
#      2026-11-28, W05 5310f170). `AXV_XHCI_CPU=host,phys-bits=39,host-phys-bits=off` puts it at 0x7000000000 and
#      the driver then runs. The default stays honest: no override, so that failure shows.
#      AXV_XHCI_DEVICES (default "usb-kbd", space separated -device names), AXV_XHCI_EXPECT (default "0627:0001",
#      the vendor:product QEMU gives usb-kbd, usb-mouse and usb-tablet; space separated list, ALL must be reported).
#
# GUEST CONTRACT (xhci selftest; lines on COM1, CRLF tolerated; suite name `xhci` through axv_test.h):
#   `AXV-TEST BEGIN xhci` ... `AXV-TEST END xhci pass=P fail=F skip=S`
#   controller found:  `xhci: controller VVVV:DDDD at BB:DD.F`   (qemu-xhci is 1b36:000d, class 0c0330)
#   no controller:     `xhci: none`                                (and no `xhci: controller` line)
#   each root port:    `xhci: port N ...`        (N = 1-based port number)
#   each device:       `xhci: device port N VVVV:DDDD ...`         (vendor:product from the device descriptor)
# MODES (all need the guest to end the run itself; QEMU exit 33 = pass reported by the glue, 35 = fail):
#   present   `-device qemu-xhci` + the devices above: exit 33, END xhci fail=0 skip=0, `controller 1b36:000d`,
#             >= 1 port line, every AXV_XHCI_EXPECT id in a `device port` line
#   none      no controller at all: exit 33, END xhci fail=0, `xhci: none`, NO controller/port/device lines
#   mutation  run `present` with an ISO whose driver was mutated (e.g. wrong cycle bit): PASS only if the boot FAILS
#             (exit 35 and END xhci fail>=1), i.e. the test catches it. Anything else is a FAIL of the runner.
# Fail fast: no `AXV-TEST BEGIN xhci` 20 s after the kernel banner => exit 1 "ISO has no xhci selftest".
# Exit: 0 pass, 1 fail, 2 usage / ISO missing / case file missing.
set -euo pipefail
here=$(dirname -- "$(realpath -- "$0")")
mode=${1:-}
case $mode in present|none|mutation) ;; *) echo "usage: xhci-q35-run.sh present|none|mutation [ISO]" >&2; exit 2 ;; esac
iso=${2:-${AXV_ISO:-$here/../../build/test/axiovarn.iso}}
if [ ! -f "$iso" ]; then
  echo "xhci-q35-run: ISO not found: $iso" >&2
  echo "xhci-q35-run: build the boot-test ISO with the xhci selftest first: make test-iso (writes build/test/axiovarn.iso), or pass the ISO path / set AXV_ISO" >&2
  exit 2
fi
casef=$here/xhci/xhci-q35.case.manual
[ -f "$casef" ] || { echo "xhci-q35-run: missing $casef" >&2; exit 2; }
ck() { sed -n "s/^$1=//p" "$casef" | head -n1; }
mem=$(ck memory); smp=$(ck smp); fw=$(ck firmware); to=$(ck timeout)
cache=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p -- "$cache"
base=$(mktemp -d "$cache/xhci-q35.XXXXXX")
qpid=
# shellcheck disable=SC2329  # invoked indirectly: installed with `trap cleanup EXIT INT TERM` below
cleanup() {
  [ -n "$qpid" ] && kill -TERM "$qpid" 2>/dev/null || true
  [ "${AXV_KEEP:-0}" = 1 ] && { echo "xhci-q35-run: keeping $base" >&2; return 0; }
  rm -rf -- "$base"
}
trap cleanup EXIT INT TERM
export AXV_RUN_DIR=$base/run TMPDIR=$base
mkdir -p -- "$AXV_RUN_DIR"
log=$AXV_RUN_DIR/serial.log
extra=()
if [ "$mode" != none ]; then
  extra=(-device "qemu-xhci,id=xhci0")
  for d in ${AXV_XHCI_DEVICES:-usb-kbd}; do extra+=(-device "$d,bus=xhci0.0"); done
fi
clean() { tr -d '\r' 2>/dev/null <"$log" || true; }
has() { clean | grep -qE -- "$1"; }
verdict=0 rc=0
fail() { echo "FAIL xhci.$mode: $*"; verdict=1; }
cpuarg=(); [ -n "${AXV_XHCI_CPU:-}" ] && cpuarg=(--cpu "$AXV_XHCI_CPU")
timeout "${to:-90}" "$here/run.sh" --iso "$iso" --debug-exit "${cpuarg[@]}" --memory "${mem:-512M}" --smp "${smp:-1}" --firmware "${fw:-uefi}" -- "${extra[@]}" &
qpid=$!
seen=0
while kill -0 "$qpid" 2>/dev/null; do
  has '^AXV-TEST BEGIN xhci' && break
  if has 'Axiovarn kernel booted'; then seen=$((seen + 1)); else seen=0; fi
  if [ "$seen" -ge 20 ]; then
    fail "no 'AXV-TEST BEGIN xhci' 20 s after the kernel banner: this ISO has no xhci selftest (built without AX_BOOT_TEST or the xhci suite)"
    kill -TERM "$qpid" 2>/dev/null || true
    break
  fi
  sleep 1
done
wait "$qpid" || rc=$?; qpid=
[ -n "${AXV_LOG_OUT:-}" ] && [ -f "$log" ] && cp -- "$log" "$AXV_LOG_OUT"
[ -n "${AXV_LOG_OUT:-}" ] && [ -f "$AXV_RUN_DIR/qemu.cmdline" ] && cp -- "$AXV_RUN_DIR/qemu.cmdline" "$AXV_LOG_OUT.cmdline"
clean | grep -E '^xhci:|^AXV-TEST (BEGIN|END) xhci|^AXV-TEST (FAIL|SKIP) xhci' || true
[ -f "$log" ] && python3 -I "$here/axv_parse.py" "$log" 2>&1 | tail -8 || true
echo "qemu exit status: $rc (33 = guest pass, 35 = guest fail, 124 = timeout)"
if [ "$verdict" = 0 ]; then
  endl=$(clean | sed -n 's/^AXV-TEST END xhci //p' | tail -n1)
  [ -n "$endl" ] || fail "no 'AXV-TEST END xhci' line (suite did not finish)"
  failn=$(sed -n 's/.*fail=\([0-9]*\).*/\1/p' <<<"$endl"); skipn=$(sed -n 's/.*skip=\([0-9]*\).*/\1/p' <<<"$endl")
  case $mode in
    present)
      [ "$rc" = 33 ] || fail "QEMU exit status $rc, expected 33"
      [ "${failn:-x}" = 0 ] && [ "${skipn:-x}" = 0 ] || fail "END xhci: '$endl', expected fail=0 skip=0 (skips would hide the device checks)"
      has '^xhci: controller 1b36:000d ' || fail "no 'xhci: controller 1b36:000d' line"
      has '^xhci: port [0-9]+' || fail "no 'xhci: port N' line"
      for id in ${AXV_XHCI_EXPECT:-0627:0001}; do
        has "^xhci: device port [0-9]+ $id" || fail "no 'xhci: device port N $id' line"
      done ;;
    none)
      [ "$rc" = 33 ] || fail "QEMU exit status $rc, expected 33"
      [ "${failn:-x}" = 0 ] || fail "END xhci: '$endl', expected fail=0"
      has '^xhci: none' || fail "no 'xhci: none' line"
      has '^xhci: (controller|port|device)' && fail "controller/port/device line although no controller was attached" ;;
    mutation)
      [ "$rc" = 35 ] || fail "mutated ISO ended with exit status $rc, expected 35: the mutation was not caught by exit status"
      [ "${failn:-0}" -ge 1 ] || fail "END xhci: '$endl', expected fail>=1: the mutation was not caught by the suite" ;;
  esac
fi
[ "$verdict" = 0 ] && echo "PASS xhci.$mode"
exit "$verdict"
