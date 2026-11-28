#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Launch Axiovarn-DEV-001 under QEMU/KVM with OVMF (Secure Boot off).
# Usage: launch.sh [--iso FILE] [--serial-log FILE] [--debug] [--dry-run] [-- extra qemu args]
set -euo pipefail
. "$(dirname "$0")/common.sh"
iso=; slog=; debug=0; dry=0
while [ $# -gt 0 ]; do case $1 in
  --iso) iso=$2; shift 2;;
  --serial-log) slog=$2; shift 2;;
  --debug) debug=1; shift;;
  --nographic) shift;;  # accepted for compatibility; headless is always on
  --dry-run) dry=1; shift;;
  --) shift; break;;
  *) echo "unknown arg $1" >&2; exit 2;;
esac; done
axv_guard_file "$DISK"; axv_guard_file "$VARS"
[ -n "$iso" ] && { axv_guard_file "$iso"; [ -f "$iso" ] || { echo "no such iso $iso" >&2; exit 1; }; }
free_kb=$(df --output=avail -k "$VM_DIR" | tail -1 | tr -d ' ')
if [ "$free_kb" -lt $((MIN_FREE_GIB*1024*1024)) ]; then
  echo "refusing: only $((free_kb/1024/1024)) GiB free on $VM_DIR (need >= $MIN_FREE_GIB GiB)" >&2; exit 1; fi
[ -f "$DISK" ] || { echo "disk $DISK missing: run create.sh first" >&2; exit 1; }
[ -f "$VARS" ] || { echo "vars $VARS missing: run create.sh first" >&2; exit 1; }
args=(qemu-system-x86_64 -name "$VM_NAME" -machine q35,accel=kvm -cpu host -smp "$VCPUS" -m "$RAM"
  -drive if=pflash,format=raw,readonly=on,file="$OVMF_CODE"
  -drive if=pflash,format=raw,file="$VARS"
  -drive if=none,id=sys,format=qcow2,file="$DISK",discard=unmap -device virtio-blk-pci,drive=sys,bootindex=2
  -netdev user,id=n0 -device virtio-net-pci,netdev=n0
  -device virtio-rng-pci -rtc base=utc)
[ -n "$iso" ] && args+=(-drive if=none,id=cd,format=raw,media=cdrom,readonly=on,file="$iso" -device ide-cd,drive=cd,bootindex=1)
# Always headless: agents never open GUI windows. Use serial (and QMP/screendump for pictures).
args+=(-display none)
if [ -n "$slog" ]; then args+=(-serial "file:$slog")
else args+=(-serial mon:stdio); fi
[ "$debug" = 1 ] && args+=(-s -S -d guest_errors)
args+=("$@")
if [ "$dry" = 1 ]; then printf '%q ' "${args[@]}"; echo; exit 0; fi
exec "${args[@]}"
