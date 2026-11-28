#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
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
#   ISO_ROOT     staging directory    (default $BUILD/iso_root). OUT and ISO_ROOT must
#                resolve inside $BUILD. ISO_ROOT is deleted only if it holds the
#                marker file written by this script.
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
ISO_ROOT=${ISO_ROOT:-$BUILD/iso_root}

die() { echo "mkiso.sh: error: $*" >&2; exit 1; }

command -v "$XORRISO" >/dev/null || die "xorriso not found"
command -v "$LIMINE" >/dev/null || die "limine not found"
[ -f "$KERNEL" ] || die "kernel not found: $KERNEL (build it first or set KERNEL=)"
[ -f "$LIMINE_CONF" ] || die "config not found: $LIMINE_CONF"
for f in limine-bios-cd.bin limine-uefi-cd.bin limine-bios.sys BOOTX64.EFI; do
    [ -f "$LIMINE_DIR/$f" ] || die "missing $LIMINE_DIR/$f"
done

# Validate options before anything is created or deleted.
if [ -n "${BOOT_TIMEOUT:-}" ]; then
    case "$BOOT_TIMEOUT" in
        ''|*[!0-9]*) die "BOOT_TIMEOUT must be a non-negative integer, got '$BOOT_TIMEOUT'" ;;
    esac
    grep -q '^timeout:' "$LIMINE_CONF" || die "no 'timeout:' line in $LIMINE_CONF to rewrite"
fi

# Safety. Everything this script writes or deletes must be inside the build
# directory. Paths are resolved with realpath -m first, so symlinks, "..", "."
# and relative spellings cannot sneak out. ISO_ROOT is only ever deleted when
# it carries the marker file this script wrote into it on an earlier run.
MARKER=.axiovarn-iso-root
SCRIPT_DIR=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)
REPO_ROOT=$(realpath -- "$SCRIPT_DIR/..")
BUILD_REAL=$(realpath -m -- "$BUILD")
OUT_REAL=$(realpath -m -- "$OUT")
ISO_ROOT_REAL=$(realpath -m -- "$ISO_ROOT")

# inside A B: B is strictly below directory A.
inside() { case "$2" in "$1"/*) return 0 ;; *) return 1 ;; esac; }
# covers A B: B equals A or is below A.
covers() { [ "$1" = "$2" ] || inside "$1" "$2"; }

for p in "$BUILD_REAL" "$OUT_REAL" "$ISO_ROOT_REAL"; do
    case "$p" in
        /dev|/dev/*) die "refusing device path: $p" ;;
    esac
    [ ! -b "$p" ] || die "refusing block device: $p"
done

# The build directory itself must not be /, $HOME, the repo root or the cwd.
for protected in / "${HOME:-/}" "$REPO_ROOT" "$(pwd -P)"; do
    [ "$BUILD_REAL" != "$protected" ] || die "BUILD resolves to $protected, refusing (use a subdirectory such as build/)"
done

inside "$BUILD_REAL" "$OUT_REAL" || die "OUT must be inside the build directory: $OUT -> $OUT_REAL (BUILD=$BUILD_REAL)"
inside "$BUILD_REAL" "$ISO_ROOT_REAL" || die "ISO_ROOT must be inside the build directory: $ISO_ROOT -> $ISO_ROOT_REAL (BUILD=$BUILD_REAL)"
[ ! -d "$OUT_REAL" ] || die "OUT is a directory: $OUT_REAL"

# ISO_ROOT must not equal or contain /, $HOME, the repo or the cwd.
for protected in / "${HOME:-/}" "$REPO_ROOT" "$(pwd -P)"; do
    ! covers "$ISO_ROOT_REAL" "$protected" || die "ISO_ROOT $ISO_ROOT_REAL contains protected directory $protected, refusing"
done
[ "$ISO_ROOT_REAL" != "$(dirname "$OUT_REAL")" ] || die "ISO_ROOT must not be the directory holding OUT"

mkdir -p "$BUILD_REAL"
if [ -e "$ISO_ROOT_REAL" ] || [ -L "$ISO_ROOT_REAL" ]; then
    [ -d "$ISO_ROOT_REAL" ] || die "ISO_ROOT exists and is not a directory: $ISO_ROOT_REAL"
    # Staging dirs left by older versions of this script have no marker. Accept
    # them only if every top-level entry is exactly "boot" or "EFI" and the files
    # this script always stages are present.
    legacy=1
    shopt -s nullglob dotglob
    for e in "$ISO_ROOT_REAL"/*; do
        case "${e##*/}" in boot|EFI) ;; *) legacy=0 ;; esac
    done
    shopt -u nullglob dotglob
    [ -f "$ISO_ROOT_REAL/boot/limine/limine.conf" ] && [ -f "$ISO_ROOT_REAL/EFI/BOOT/BOOTX64.EFI" ] || legacy=0
    [ -f "$ISO_ROOT_REAL/$MARKER" ] || [ "$legacy" = 1 ] || die "ISO_ROOT exists but was not created by mkiso.sh (no $MARKER): $ISO_ROOT_REAL. Not deleting it; remove it yourself or choose another path."
    rm -rf -- "$ISO_ROOT_REAL"
fi
ISO_ROOT=$ISO_ROOT_REAL
OUT=$OUT_REAL
mkdir -p "$ISO_ROOT"
: > "$ISO_ROOT/$MARKER"
mkdir -p "$ISO_ROOT/boot/limine" "$ISO_ROOT/EFI/BOOT"
cp "$KERNEL" "$ISO_ROOT/boot/kernel.elf"
cp "$LIMINE_CONF" "$ISO_ROOT/boot/limine/limine.conf"
if [ -n "${BOOT_TIMEOUT:-}" ]; then
    conf="$ISO_ROOT/boot/limine/limine.conf"
    sed -i "s/^timeout:.*/timeout: $BOOT_TIMEOUT/" "$conf"
fi
cp "$LIMINE_DIR/limine-bios.sys" "$LIMINE_DIR/limine-bios-cd.bin" \
   "$LIMINE_DIR/limine-uefi-cd.bin" "$ISO_ROOT/boot/limine/"
cp "$LIMINE_DIR/BOOTX64.EFI" "$ISO_ROOT/EFI/BOOT/"

rm -f -- "$OUT"
"$XORRISO" -as mkisofs -R -r -J \
    -b boot/limine/limine-bios-cd.bin \
    -no-emul-boot -boot-load-size 4 -boot-info-table \
    -hfsplus -apm-block-size 2048 \
    --efi-boot boot/limine/limine-uefi-cd.bin \
    -efi-boot-part --efi-boot-image --protective-msdos-label \
    -m "$MARKER" \
    "$ISO_ROOT" -o "$OUT" 2>&1 | sed 's/^/xorriso: /' >&2

# Make the ISO bootable on legacy BIOS too.
"$LIMINE" bios-install "$OUT" >&2

echo "mkiso.sh: built $OUT"
