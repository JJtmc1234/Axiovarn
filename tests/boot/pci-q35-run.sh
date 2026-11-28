#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# tests/boot/pci-q35-run.sh - run the pci-q35 case headless with a virtio-blk attached (L01-W09).
# Settings (memory, smp, firmware, timeout) come from tests/boot/pci/pci-q35.case.manual, which is not in
# tests/boot/cases/ on purpose: `make test` would boot it without the virtio-blk (extra-args key pending, L08).
# usage: pci-q35-run.sh [ISO] [--dry-run]
#   ISO default: $AXV_ISO, else build/test/axiovarn.iso. It must be the BOOT-TEST ISO (kernel built with
#   -DAX_BOOT_TEST, which runs the pci selftest); the normal build/axiovarn.iso has no selftest and would
#   only idle. Build the test ISO with `make test-iso` (Makefile/make/targets.mk: TEST_BUILD=build/test).
#   Exit: 0/33 pass, 1 = pci checks or guard failed (also: no pci suite output at all), 2 = ISO missing,
#   other = QEMU/harness status (124 = timeout).
# Scratch (disk image, run dir, serial log) lives in a private mktemp dir under
# ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, never /tmp. The 1 MiB virtio disk is file-backed
# and attached snapshot=on, so even the image is never written. Only that private dir is deleted
# afterwards (unless AXV_KEEP=1); the serial log is copied to $AXV_LOG_OUT if set.
set -euo pipefail
here=$(dirname -- "$(realpath -- "$0")")
iso=${1:-${AXV_ISO:-$here/../../build/test/axiovarn.iso}}
if [ ! -f "$iso" ]; then
  echo "pci-q35-run: ISO not found: $iso" >&2
  echo "pci-q35-run: build the boot-test ISO first: make test-iso   (writes build/test/axiovarn.iso), or pass the ISO path / set AXV_ISO" >&2
  exit 2
fi
dry=()
[ "${2:-}" = --dry-run ] && dry=(--dry-run)
cache=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p -- "$cache"
base=$(mktemp -d "$cache/pci-q35.XXXXXX")
if [ "${AXV_KEEP:-0}" = 1 ]; then echo "pci-q35-run: keeping $base" >&2; else trap 'rm -rf -- "$base"' EXIT INT TERM; fi
export AXV_RUN_DIR=$base/run TMPDIR=$base
mkdir -p -- "$AXV_RUN_DIR"
img=$base/vd0.img
truncate -s 1M "$img"
casef=$here/pci/pci-q35.case.manual
[ -f "$casef" ] || { echo "pci-q35-run: missing $casef" >&2; exit 2; }
ck() { sed -n "s/^$1=//p" "$casef" | head -n1; }
mem=$(ck memory); smp=$(ck smp); fw=$(ck firmware); to=$(ck timeout)
rc=0
log=$AXV_RUN_DIR/serial.log
nosuite=0
timeout "${to:-90}" "$here/run.sh" --iso "$iso" --debug-exit --memory "${mem:-512M}" --smp "${smp:-1}" --firmware "${fw:-uefi}" "${dry[@]}" -- \
  -drive "if=none,id=vd0,file=$img,format=raw,snapshot=on" \
  -device "virtio-blk-pci,drive=vd0" &
qpid=$!
# Fail fast: the selftest runs right after the kernel banner. If the banner is up and no
# `AXV-TEST BEGIN pci` follows within 20 s, the ISO has no selftest (built without AX_BOOT_TEST): stop now
# instead of idling until the case timeout.
if [ -z "${dry[*]:-}" ]; then
  seen=0
  while kill -0 "$qpid" 2>/dev/null; do
    if [ -f "$log" ]; then
      if grep -q 'AXV-TEST BEGIN pci' -- "$log"; then break; fi
      if grep -q 'Axiovarn kernel booted' -- "$log"; then seen=$((seen + 1)); else seen=0; fi
      if [ "$seen" -ge 20 ]; then nosuite=1; kill -TERM "$qpid" 2>/dev/null || true; break; fi
    fi
    sleep 1
  done
fi
wait "$qpid" || rc=$?
# Evidence: raw serial log plus the exact QEMU command line (shows accel, machine, devices).
[ -n "${AXV_LOG_OUT:-}" ] && [ -f "$AXV_RUN_DIR/serial.log" ] && cp -- "$AXV_RUN_DIR/serial.log" "$AXV_LOG_OUT"
[ -n "${AXV_LOG_OUT:-}" ] && [ -f "$AXV_RUN_DIR/qemu.cmdline" ] && cp -- "$AXV_RUN_DIR/qemu.cmdline" "$AXV_LOG_OUT.cmdline"
[ -f "$AXV_RUN_DIR/serial.log" ] && python3 -I "$here/axv_parse.py" "$AXV_RUN_DIR/serial.log" 2>&1 | tail -20 || true
# This case exists to exercise the virtio-blk. The selftest SKIPs those checks when no virtio-blk is on
# the bus (so other boot cases can share the ISO), which would be a silent pass here. So the dedicated
# case fails unless the guest says "pci: virtio-blk present" AND the pci suite ended with skip=0.
if [ -z "${dry[*]:-}" ]; then
  clean=$(tr -d '\r' <"$log" 2>/dev/null || true)   # printk lines end in CRLF
  if [ "$nosuite" = 1 ] || ! grep -q 'AXV-TEST BEGIN pci' <<<"$clean"; then
    echo "pci-q35-run: FAIL: no pci suite output ('AXV-TEST BEGIN pci' missing): this ISO was probably built without AX_BOOT_TEST (use make test-iso, build/test/axiovarn.iso)" >&2
    rc=1
  elif ! grep -qx 'pci: virtio-blk present' <<<"$clean" || ! grep -qE '^AXV-TEST END pci pass=[0-9]+ fail=0 skip=0$' <<<"$clean"; then
    echo "pci-q35-run: FAIL: log lacks 'pci: virtio-blk present' and/or 'AXV-TEST END pci ... fail=0 skip=0' (skipped checks do not count as a pass here)" >&2
    case $rc in 0|33) rc=1 ;; esac
  fi
fi
echo "pci-q35-run: qemu exit $rc (33 = guest success, 35 = guest failure; read the serial log, do not trust this alone)"
exit "$rc"
