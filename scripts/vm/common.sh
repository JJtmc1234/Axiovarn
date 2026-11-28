# SPDX-License-Identifier: MIT
# Shared settings for Axiovarn-DEV-001. Sourced, not executed.
VM_NAME=Axiovarn-DEV-001
VM_DIR=${AXV_VM_DIR:-$HOME/vms/$VM_NAME}
DISK=$VM_DIR/disk.qcow2
VARS=$VM_DIR/OVMF_VARS.fd
OVMF_CODE=/usr/share/edk2/x64/OVMF_CODE.4m.fd
OVMF_VARS_TEMPLATE=/usr/share/edk2/x64/OVMF_VARS.4m.fd
VCPUS=16
RAM=64G
DISK_SIZE=2T
MIN_FREE_GIB=${AXV_MIN_FREE_GIB:-300}

# Safety: the disk image must be a regular file, never a block device.
axv_guard_file() {
  local p=$1
  if [ -e "$p" ] && [ ! -f "$p" ]; then
    echo "refusing: $p is not a regular file" >&2; return 1
  fi
  case "$(readlink -f -- "$p")" in
    /dev/*) echo "refusing: $p resolves into /dev" >&2; return 1;;
  esac
}
