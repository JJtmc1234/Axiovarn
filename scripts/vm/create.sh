#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Create the sparse qcow2 and OVMF vars. Refuses to overwrite. Never touches block devices.
set -euo pipefail
. "$(dirname "$0")/common.sh"
mkdir -p "$VM_DIR"; axv_guard_file "$DISK"; axv_guard_file "$VARS"
dev=$(df --output=source "$VM_DIR" | tail -1)
echo "target fs: $dev (free: $(df -h --output=avail "$VM_DIR" | tail -1 | tr -d ' '))"
[ -e "$DISK" ] && { echo "$DISK exists, not overwriting" >&2; exit 1; }
qemu-img create -f qcow2 -o preallocation=off,lazy_refcounts=on,cluster_size=64k "$DISK" "$DISK_SIZE"
[ -e "$VARS" ] || cp "$OVMF_VARS_TEMPLATE" "$VARS"
qemu-img info "$DISK"
