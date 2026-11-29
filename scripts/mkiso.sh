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
#   BOOT_TIMEOUT Limine menu timeout in seconds, 0..9999, applied to the staged config
#                only (boot/limine.conf is never modified). Default: keep the
#                value in the config. Use BOOT_TIMEOUT=0 for fast test ISOs.
#   INITRAMFS    optional initramfs file, added as a Limine module to the staged config
#                only. Staged as /boot/initramfs.cpio, or /boot/initramfs.cpio.gz when the
#                file starts with the gzip magic 1f 8b (by content, not by file name)
#   ISO_ROOT     staging directory    (default $BUILD/iso_root). OUT and ISO_ROOT must
#                resolve inside $BUILD. ISO_ROOT is deleted only if it holds the
#                marker file written by this script.
#   SOURCE_DATE_EPOCH  optional, decimal digits only (anything else is refused). When set
#                non-empty, every file staged under ISO_ROOT gets this mtime, so the
#                ISO 9660, Rock Ridge and HFS+ records do not carry the build time and
#                two builds of the same inputs give the same ISO. xorriso already uses
#                it for the volume dates. When unset or empty nothing is touched.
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
if [ -n "${BOOT_TIMEOUT+set}" ]; then
    # 1 to 4 decimal digits only (0..9999). Huge values hang Limine at the menu.
    [[ "$BOOT_TIMEOUT" =~ ^[0-9]{1,4}$ ]] || die "BOOT_TIMEOUT must be 1 to 4 digits (0..9999), got '$BOOT_TIMEOUT'"
    BOOT_TIMEOUT=$((10#$BOOT_TIMEOUT))
    grep -q '^timeout:' "$LIMINE_CONF" || die "no 'timeout:' line in $LIMINE_CONF to rewrite"
fi

# SOURCE_DATE_EPOCH: digits only, so it can never be taken for an option by touch.
# An empty value counts as unset (xorriso itself fails on an empty one).
if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then
    [[ "$SOURCE_DATE_EPOCH" =~ ^[0-9]{1,15}$ ]] || die "SOURCE_DATE_EPOCH must be decimal digits, got '$SOURCE_DATE_EPOCH'"
else
    unset SOURCE_DATE_EPOCH
fi

# Optional initramfs module: INITRAMFS=<file>. Checked here, before anything is
# deleted, because Limine panics at boot if a module_path file is missing.
if [ -n "${INITRAMFS+set}" ]; then
    [ -n "$INITRAMFS" ] || die "INITRAMFS is set but empty"
    case "$INITRAMFS" in
        *,*) die "INITRAMFS path must not contain a comma" ;;
        *$'\n'*|*$'\r'*) die "INITRAMFS path must not contain a newline" ;;
    esac
    [ -e "$INITRAMFS" ] || die "INITRAMFS not found: $INITRAMFS"
    [ -f "$INITRAMFS" ] || die "INITRAMFS is not a regular file: $INITRAMFS"
    [ -r "$INITRAMFS" ] || die "INITRAMFS is not readable: $INITRAMFS"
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
# Stage the initramfs as /boot/initramfs.cpio (raw newc) or /boot/initramfs.cpio.gz (gzip magic 1f 8b) and
# add a module_path line to the STAGED config only; boot/limine.conf is never changed. The line goes at the
# end, so it belongs to the last entry in the config.
if [ -n "${INITRAMFS:-}" ]; then
    initrd_name=initramfs.cpio
    [ "$(head -c2 -- "$INITRAMFS" | od -An -tx1 | tr -d ' \n')" = 1f8b ] && initrd_name=initramfs.cpio.gz
    cp -- "$INITRAMFS" "$ISO_ROOT/boot/$initrd_name"
    conf="$ISO_ROOT/boot/limine/limine.conf"
    [ -z "$(tail -c1 "$conf")" ] || printf '\n' >> "$conf"
    printf '    module_path: boot():/boot/%s\n' "$initrd_name" >> "$conf"
    echo "mkiso.sh: staged config line: $(tail -n1 "$conf" | sed 's/^ *//') (from $INITRAMFS)" >&2
fi
cp "$LIMINE_DIR/limine-bios.sys" "$LIMINE_DIR/limine-bios-cd.bin" \
   "$LIMINE_DIR/limine-uefi-cd.bin" "$ISO_ROOT/boot/limine/"
cp "$LIMINE_DIR/BOOTX64.EFI" "$ISO_ROOT/EFI/BOOT/"

# Reproducible builds: with SOURCE_DATE_EPOCH set, give every staged file and directory
# the same mtime. cp stamps the build time, which xorriso copies into the ISO 9660,
# Rock Ridge and HFS+ records. Only paths under $ISO_ROOT are touched (-h: never follow a link).
if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then
    find "$ISO_ROOT" -exec touch -h -d "@$SOURCE_DATE_EPOCH" -- {} +
fi

# Build into OUT.tmp (same directory, same checks as OUT) and move it into place
# only when complete, so OUT is never a truncated image, even after SIGKILL.
TMP=$OUT.tmp
TMP_REAL=$(realpath -m -- "$TMP")
inside "$BUILD_REAL" "$TMP_REAL" || die "temporary file must be inside the build directory: $TMP_REAL"
case "$TMP_REAL" in /dev|/dev/*) die "refusing device path: $TMP_REAL" ;; esac
[ ! -b "$TMP_REAL" ] || die "refusing block device: $TMP_REAL"
[ ! -d "$TMP_REAL" ] || die "temporary file is a directory: $TMP_REAL"
TMP=$TMP_REAL
CHILD=""
cleanup() {
    [ -z "$CHILD" ] || { pkill -TERM -P "$CHILD" 2>/dev/null || true; kill "$CHILD" 2>/dev/null || true; }
    rm -f -- "$TMP"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
rm -f -- "$TMP"   # leftover from a SIGKILLed run; rm -f removes a symlink, not its target
mkdir -p -- "$(dirname -- "$OUT")"   # already known to be inside the build directory
# Run xorriso in the background and wait, so INT/TERM traps fire at once and
# clean up instead of waiting for xorriso to finish.
(
    set -o pipefail
    "$XORRISO" -as mkisofs -R -r -J \
        -b boot/limine/limine-bios-cd.bin \
        -no-emul-boot -boot-load-size 4 -boot-info-table \
        -hfsplus -apm-block-size 2048 \
        --efi-boot boot/limine/limine-uefi-cd.bin \
        -efi-boot-part --efi-boot-image --protective-msdos-label \
        -m "$MARKER" \
        "$ISO_ROOT" -o "$TMP" 2>&1 | sed 's/^/xorriso: /' >&2
) &
CHILD=$!
wait "$CHILD"
CHILD=""

# Make the ISO bootable on legacy BIOS too (on the temporary file, before the move).
"$LIMINE" bios-install "$TMP" >&2

mv -f -- "$TMP" "$OUT"
trap - EXIT
echo "mkiso.sh: built $OUT"
