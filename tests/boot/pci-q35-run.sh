#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# tests/boot/pci-q35-run.sh - run the pci-q35 case headless with a virtio-blk attached (L01-W09).
# usage: pci-q35-run.sh [ISO] [--dry-run]   (ISO default: $AXV_ISO or build/axiovarn.iso)
# Scratch (disk image, run dir, serial log) lives in a private mktemp dir under
# ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, never /tmp. The 1 MiB virtio disk is file-backed
# and attached snapshot=on, so even the image is never written. Only that private dir is deleted
# afterwards (unless AXV_KEEP=1); the serial log is copied to $AXV_LOG_OUT if set.
set -euo pipefail
here=$(dirname -- "$(realpath -- "$0")")
iso=${1:-${AXV_ISO:-$here/../../build/axiovarn.iso}}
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
rc=0
"$here/run.sh" --iso "$iso" --debug-exit "${dry[@]}" -- \
  -drive "if=none,id=vd0,file=$img,format=raw,snapshot=on" \
  -device "virtio-blk-pci,drive=vd0" || rc=$?
# Evidence: raw serial log plus the exact QEMU command line (shows accel, machine, devices).
[ -n "${AXV_LOG_OUT:-}" ] && [ -f "$AXV_RUN_DIR/serial.log" ] && cp -- "$AXV_RUN_DIR/serial.log" "$AXV_LOG_OUT"
[ -n "${AXV_LOG_OUT:-}" ] && [ -f "$AXV_RUN_DIR/qemu.cmdline" ] && cp -- "$AXV_RUN_DIR/qemu.cmdline" "$AXV_LOG_OUT.cmdline"
[ -f "$AXV_RUN_DIR/serial.log" ] && python3 -I "$here/axv_parse.py" "$AXV_RUN_DIR/serial.log" 2>&1 | tail -20 || true
echo "pci-q35-run: qemu exit $rc (33 = guest success, 35 = guest failure; read the serial log, do not trust this alone)"
exit "$rc"
