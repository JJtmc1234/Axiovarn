#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Offline qcow2 snapshots. Usage: snapshot.sh {save|list|restore|delete} [name]
set -euo pipefail
. "$(dirname "$0")/common.sh"
axv_guard_file "$DISK"
if pgrep -f "name $VM_NAME" >/dev/null; then echo "VM is running; shut it down first" >&2; exit 1; fi
case ${1:-} in
  save) qemu-img snapshot -c "${2:-$(date +%Y%m%d-%H%M%S)}" "$DISK";;
  list) qemu-img snapshot -l "$DISK";;
  restore) [ -n "${2:-}" ] || exit 2; qemu-img snapshot -a "$2" "$DISK";;
  delete) [ -n "${2:-}" ] || exit 2; qemu-img snapshot -d "$2" "$DISK";;
  *) echo "usage: $0 {save|list|restore|delete} [name]" >&2; exit 2;;
esac
