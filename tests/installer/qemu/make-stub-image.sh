#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# STUB image builder for the T038 QEMU UEFI boot test (L09-W06).
# This is NOT tools/installer/mkimage. It exists only until the real image writer lands, and it
# builds the same shape by hand: GPT, FAT32 ESP, Limine BOOTX64.EFI, limine.conf, kernel.elf.
# Image FILES only: no device, no sudo, no mount, no loop device.
#   make-stub-image.sh OUT.img KERNEL.elf [--corrupt-bootloader]
set -eu
out=${1:?out image}; kernel=${2:?kernel.elf}; corrupt=${3:-}
LIMINE_DIR=${LIMINE_DIR:-/usr/share/limine}
CONF_SRC=${CONF_SRC:-boot/limine.conf}
die() { echo "FAIL make-stub-image: $*" >&2; exit 70; }
for t in sgdisk mformat mcopy mmd truncate; do command -v "$t" >/dev/null || die "missing tool $t"; done
for f in "$kernel" "$LIMINE_DIR/BOOTX64.EFI" "$CONF_SRC"; do [ -f "$f" ] || die "missing file $f"; done
case $(realpath -m -- "$out") in /dev/*|/proc/*|/sys/*|/tmp/*) die "refusing output path $out";; esac
# Fresh files only: never overwrite or remove anything that already exists (callers use their own mktemp dir).
[ ! -e "$out" ] && [ ! -L "$out" ] || die "output already exists, refusing to touch it: $out"
truncate -s 64M "$out"
sgdisk -o -n 1:2048:+48M -t 1:EF00 -c 1:ESP "$out" >/dev/null
off=$((2048*512))
mformat -i "$out@@$off" -F -v AXESP ::
mmd -i "$out@@$off" ::/EFI ::/EFI/BOOT ::/boot ::/boot/limine
if [ "$corrupt" = --corrupt-bootloader ]; then
  # same size as the real loader, all zero bytes: firmware finds the file but it is not a valid PE image
  head -c "$(stat -c %s "$LIMINE_DIR/BOOTX64.EFI")" /dev/zero > "$out.zero"
  mcopy -i "$out@@$off" "$out.zero" ::/EFI/BOOT/BOOTX64.EFI
  rm -f -- "$out.zero"
else
  mcopy -i "$out@@$off" "$LIMINE_DIR/BOOTX64.EFI" ::/EFI/BOOT/BOOTX64.EFI
fi
sed 's/^timeout:.*/timeout: 0/' "$CONF_SRC" > "$out.conf"
mcopy -i "$out@@$off" "$out.conf" ::/boot/limine/limine.conf
rm -f -- "$out.conf"
mcopy -i "$out@@$off" "$kernel" ::/boot/kernel.elf
