#!/usr/bin/env bash
# Build a hybrid BIOS+UEFI Axiovarn ISO with xorriso and Limine.
# Writes only under the build directory. Never touches physical disks.
#
# Variables (environment or VAR=value arguments):
#   KERNEL       kernel ELF           (default $BUILD/kernel.elf)
#   OUT          output ISO           (default $ISO, else $BUILD/axiovarn.iso)
#   BUILD        build directory      (default build)
#   ISO          output ISO, as set by the Makefile (OUT wins over ISO)
#   LIMINE_CONF  Limine config        (default boot/limine.conf)
#   LIMINE_DIR   Limine data files    (default /usr/share/limine)
#   LIMINE       limine binary        (default limine)
#   XORRISO      xorriso binary       (default xorriso)
#   BOOT_TIMEOUT Limine menu timeout in seconds, applied to the staged config
#                only (boot/limine.conf is never modified). Default: keep the
#                value in the config. Use BOOT_TIMEOUT=0 for fast test ISOs.
#   ISO_ROOT     staging directory    (default <dir of OUT>/iso_root)
set -euo pipefail

for arg in "$@"; do
    case "$arg" in
        [A-Z_]*=*) export "${arg%%=*}=${arg#*=}" ;;
        *) echo "mkiso.sh: unknown argument '$arg'" >&2; exit 2 ;;
    esac
done

BUILD=${BUILD:-build}
KERNEL=${KERNEL:-$BUILD/kernel.elf}
OUT=${OUT:-${ISO:-$BUILD/axiovarn.iso}}
LIMINE_CONF=${LIMINE_CONF:-boot/limine.conf}
LIMINE_DIR=${LIMINE_DIR:-/usr/share/limine}
LIMINE=${LIMINE:-limine}
XORRISO=${XORRISO:-xorriso}
BUILD_DIR=$(dirname "$OUT")
ISO_ROOT=${ISO_ROOT:-$BUILD_DIR/iso_root}

die() { echo "mkiso.sh: error: $*" >&2; exit 1; }

command -v "$XORRISO" >/dev/null || die "xorriso not found"
command -v "$LIMINE" >/dev/null || die "limine not found"
[ -f "$KERNEL" ] || die "kernel not found: $KERNEL (build it first or set KERNEL=)"
[ -f "$LIMINE_CONF" ] || die "config not found: $LIMINE_CONF"
for f in limine-bios-cd.bin limine-uefi-cd.bin limine-bios.sys BOOTX64.EFI; do
    [ -f "$LIMINE_DIR/$f" ] || die "missing $LIMINE_DIR/$f"
done

# Safety: output and staging must be relative to a build dir, never a device.
for p in "$OUT" "$ISO_ROOT"; do
    rp=$(realpath -m -- "$p")
    case "$rp" in
        /dev|/dev/*) die "refusing device path: $p" ;;
    esac
    [ ! -b "$rp" ] || die "refusing block device: $p"
done

mkdir -p "$BUILD_DIR"
rm -rf "$ISO_ROOT"
mkdir -p "$ISO_ROOT/boot/limine" "$ISO_ROOT/EFI/BOOT"
cp "$KERNEL" "$ISO_ROOT/boot/kernel.elf"
cp "$LIMINE_CONF" "$ISO_ROOT/boot/limine/limine.conf"
if [ -n "${BOOT_TIMEOUT:-}" ]; then
    case "$BOOT_TIMEOUT" in
        ''|*[!0-9]*) die "BOOT_TIMEOUT must be a non-negative integer, got '$BOOT_TIMEOUT'" ;;
    esac
    conf="$ISO_ROOT/boot/limine/limine.conf"
    grep -q '^timeout:' "$conf" || die "no 'timeout:' line in $LIMINE_CONF to rewrite"
    sed -i "s/^timeout:.*/timeout: $BOOT_TIMEOUT/" "$conf"
fi
cp "$LIMINE_DIR/limine-bios.sys" "$LIMINE_DIR/limine-bios-cd.bin" \
   "$LIMINE_DIR/limine-uefi-cd.bin" "$ISO_ROOT/boot/limine/"
cp "$LIMINE_DIR/BOOTX64.EFI" "$ISO_ROOT/EFI/BOOT/"

rm -f "$OUT"
"$XORRISO" -as mkisofs -R -r -J \
    -b boot/limine/limine-bios-cd.bin \
    -no-emul-boot -boot-load-size 4 -boot-info-table \
    -hfsplus -apm-block-size 2048 \
    --efi-boot boot/limine/limine-uefi-cd.bin \
    -efi-boot-part --efi-boot-image --protective-msdos-label \
    "$ISO_ROOT" -o "$OUT" 2>&1 | sed 's/^/xorriso: /' >&2

# Make the ISO bootable on legacy BIOS too.
"$LIMINE" bios-install "$OUT" >&2

echo "mkiso.sh: built $OUT"
