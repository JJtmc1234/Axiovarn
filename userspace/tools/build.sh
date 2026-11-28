#!/bin/sh
# SPDX-License-Identifier: MIT
# userspace/tools/build.sh (owner L05-W06): build toybox static against Axiovarn's musl.
#
# STATUS: HOST-BUILT 2026-11-28 after Q93 option A (3 builds, identical sha256). NOT QEMU-TESTED.
# Building pinned tarballs is allowed by JJ's Q93 answer (docs/DECISIONS.md): unprivileged,
# sha256 verified first, scratch under ~/.cache/axiovarn/<id>. `--check` only reads and prints.
# toybox.config in this directory is the .config this build generated (committed for review).
#
# Usage: userspace/tools/build.sh [--check]
# Env:
#   BUILD           build dir (default build)
#   TOYBOX_TARBALL  path to toybox-0.8.12.tar.gz (copied, never modified).
#                   Default $BUILD/userspace/tools/dl/<tarball>. Downloading
#                   happens only if AXV_FETCH=1 and the file is absent.
#   SYSROOT         musl sysroot (default $BUILD/userspace/musl/sysroot; built by
#                   userspace/musl/build.sh)
#   CC              default clang; AR not needed
# Output: $BUILD/userspace/tools/toybox (one multicall binary) and one hardlink
#   per applet ($BUILD/userspace/tools/{ls,cat,echo,mkdir}; ps comes from build-axps.sh), which is the
#   layout userspace/rootfs/layout.manifest packs (rootfs files are regular, so
#   hardlinks are packed as separate copies for now).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
. "$here/toybox.pin"
BUILD=${BUILD:-build}
case $BUILD in /*) ;; *) BUILD=$root/$BUILD ;; esac
T=$BUILD/userspace/tools
SYSROOT=${SYSROOT:-$BUILD/userspace/musl/sysroot}
CC=${CC:-clang}
TARBALL=${TOYBOX_TARBALL:-$T/dl/toybox-$TOYBOX_VERSION.tar.gz}
APPLETS=$(sed -e 's/#.*//' "$here/applets.list" | tr -s ' \n' ' ')
die() { echo "tools/build.sh: $*" >&2; exit 1; }

if [ "${1:-}" = --check ]; then
    echo "version   : $TOYBOX_VERSION (sha256 $TOYBOX_SHA256)"
    echo "tarball   : $TARBALL $([ -f "$TARBALL" ] && echo present || echo ABSENT)"
    echo "sysroot   : $SYSROOT $([ -s "$SYSROOT/lib/libc.a" ] && echo 'libc.a present' || echo 'libc.a ABSENT')"
    echo "compiler  : $CC $(command -v "$CC" >/dev/null && echo found || echo NOT FOUND)"
    echo "applets   : $APPLETS"
    echo "would build in a fresh $T/src.XXXXXX (removed on exit), output $T/toybox"
    exit 0
fi

[ -s "$SYSROOT/lib/libc.a" ] || die "no musl at $SYSROOT (run userspace/musl/build.sh first)"
command -v "$CC" >/dev/null || die "compiler $CC not found"
if [ ! -f "$TARBALL" ]; then
    [ "${AXV_FETCH:-}" = 1 ] || die "no tarball at $TARBALL (set TOYBOX_TARBALL, or AXV_FETCH=1 to download)"
    mkdir -p "$(dirname "$TARBALL")"
    curl -fsSL -o "$TARBALL.part" "$TOYBOX_URL" && mv "$TARBALL.part" "$TARBALL"
fi
echo "$TOYBOX_SHA256  $TARBALL" | sha256sum -c - || die "checksum mismatch, refusing to build"

mkdir -p "$T"
# Fresh private extraction dir created by this script and removed only by this script.
# A pre-existing $T/src (or anything else of the caller's) is never touched.
src=$(mktemp -d "$T/src.XXXXXX") || die "cannot create scratch dir under $T"
trap 'cd /; rm -r -- "$src"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
tar xzf "$TARBALL" -C "$src" --strip-components=1
cd "$src"
make allnoconfig >"$T/config.log" 2>&1 || die "allnoconfig failed, see $T/config.log"
for a in $APPLETS; do
    if grep -q "^CONFIG_$a=y" .config; then continue; fi   # e.g. TOYBOX is always on
    grep -q "^# CONFIG_$a is not set" .config || die "CONFIG_$a not found in allnoconfig"
    sed -i "s/^# CONFIG_$a is not set/CONFIG_$a=y/" .config
done
make oldconfig >>"$T/config.log" 2>&1 || die "oldconfig failed"
cp .config "$T/toybox.config"

# musl via clang: no host headers or libs. Static, non-PIE, no stack protector.
CFLAGS="--target=x86_64-unknown-linux-musl -nostdinc -isystem $SYSROOT/include -isystem $($CC -print-resource-dir)/include -Os -fno-pie -fno-stack-protector -ffunction-sections -fdata-sections"
# toybox's link line is: objects, then LDFLAGS, then detected LIBRARIES. So crt1/crti
# are just extra objects, and libc.a plus crtn.o close LDFLAGS (UNTESTED ordering).
LDFLAGS="--target=x86_64-unknown-linux-musl -nostdlib -static -no-pie -Wl,--gc-sections $SYSROOT/lib/crt1.o $SYSROOT/lib/crti.o -L$SYSROOT/lib -lc $SYSROOT/lib/crtn.o"
make CC="$CC" HOSTCC=cc CFLAGS="$CFLAGS" LDFLAGS="$LDFLAGS" \
     V=1 >"$T/make.log" 2>&1 || { tail -30 "$T/make.log" >&2; die "make failed, see $T/make.log"; }
cp toybox "$T/toybox"
for a in ls cat echo mkdir; do ln -f "$T/toybox" "$T/$a"; done
file "$T/toybox"
ls -l "$T/toybox"
