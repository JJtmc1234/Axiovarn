#!/bin/sh
# SPDX-License-Identifier: MIT
# release-check.sh: reproducible-build check. Builds the normal ISO twice in two
# different build directories with the same SOURCE_DATE_EPOCH and the same config,
# then compares sha256 of the kernel ELF, every kernel object (.o) and the ISO.
#
# Usage: scripts/release-check.sh WORKDIR
#   WORKDIR  absolute path of a new or empty private directory. Builds go to
#            WORKDIR/A and WORKDIR/B, the config to WORKDIR/config. Nothing is
#            written under the repository except what make itself does.
# Environment:
#   SOURCE_DATE_EPOCH  build time for both builds (default: HEAD commit time)
#   DEFCONFIG          make target that creates the config (default qemu_defconfig)
#   MAKE               make binary (default make)
# Exit: 0 identical, 1 different (report printed), 2 usage or tool error.
# Known reasons for a difference: docs/REPRODUCIBLE.md. Never writes to a disk device.
set -u

die() { echo "release-check: $*" >&2; exit 2; }

[ $# -eq 1 ] || { sed -n '3,16p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 2; }
WORK=$1
case $WORK in /*) ;; *) die "WORKDIR must be an absolute path: $WORK" ;; esac
case $WORK in /dev|/dev/*) die "refusing device path: $WORK" ;; esac
[ ! -b "$WORK" ] || die "refusing block device: $WORK"

for t in sha256sum find sort cmp git; do
    command -v "$t" >/dev/null 2>&1 || die "required tool not found: $t"
done
MAKE=${MAKE:-make}
command -v "$MAKE" >/dev/null 2>&1 || die "make not found: $MAKE"

ROOT=$(cd "$(dirname "$0")/.." && pwd) || die "cannot find repository root"
cd "$ROOT" || die "cannot enter $ROOT"

if [ -e "$WORK" ]; then
    [ -d "$WORK" ] || die "not a directory: $WORK"
    [ -z "$(find "$WORK" -mindepth 1 -maxdepth 1 2>/dev/null | head -n 1)" ] ||
        die "WORKDIR is not empty: $WORK"
fi
mkdir -p "$WORK" || die "cannot create $WORK"

if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
    SOURCE_DATE_EPOCH=$(git log -1 --format=%ct 2>/dev/null) ||
        die "SOURCE_DATE_EPOCH not set and git log failed"
fi
export SOURCE_DATE_EPOCH
DEFCONFIG=${DEFCONFIG:-qemu_defconfig}
CFG=$WORK/config

echo "release-check: SOURCE_DATE_EPOCH=$SOURCE_DATE_EPOCH config=$DEFCONFIG work=$WORK"
"$MAKE" CONFIG="$CFG" "$DEFCONFIG" >"$WORK/config.log" 2>&1 ||
    die "make $DEFCONFIG failed, see $WORK/config.log"
for x in A B; do
    echo "release-check: building $x"
    "$MAKE" CONFIG="$CFG" BUILD="$WORK/$x" iso >"$WORK/$x.log" 2>&1 ||
        die "build $x failed, see $WORK/$x.log"
    [ -f "$WORK/$x/kernel.elf" ] || die "build $x produced no kernel.elf"
    [ -f "$WORK/$x/axiovarn.iso" ] || die "build $x produced no axiovarn.iso"
done

sum() { sha256sum "$1" | cut -d' ' -f1; }
diffs=0
printf '%-14s %-64s %-64s %s\n' item A B result
row() {   # name fileA fileB
    a=$(sum "$2"); b=$(sum "$3")
    if [ "$a" = "$b" ]; then r=same; else r=DIFFERENT; diffs=$((diffs + 1)); fi
    printf '%-14s %s %s %s\n' "$1" "$a" "$b" "$r"
}
row kernel.elf "$WORK/A/kernel.elf" "$WORK/B/kernel.elf"
row axiovarn.iso "$WORK/A/axiovarn.iso" "$WORK/B/axiovarn.iso"

# Every kernel object. The .d dependency files hold the build directory path by
# design and are not build outputs, so they are skipped.
nobj=0; objdiff=0; list=$WORK/objdiff.txt; : >"$list"
(cd "$WORK/A" && find kobj -type f -name '*.o' | sort) >"$WORK/objects.txt"
while IFS= read -r f; do
    nobj=$((nobj + 1))
    if [ ! -f "$WORK/B/$f" ] || ! cmp -s "$WORK/A/$f" "$WORK/B/$f"; then
        objdiff=$((objdiff + 1)); echo "$f" >>"$list"
    fi
done <"$WORK/objects.txt"
[ "$nobj" -gt 0 ] || die "no kernel objects found under $WORK/A/kobj"
if [ "$objdiff" -eq 0 ]; then r=same; else r=DIFFERENT; diffs=$((diffs + 1)); fi
printf '%-14s %s objects compared, %s differ: %s\n' 'kobj/*.o' "$nobj" "$objdiff" "$r"

if [ "$diffs" -eq 0 ]; then
    echo "release-check: IDENTICAL"
    exit 0
fi

echo "release-check: DIFFERENT. Diff report (see docs/REPRODUCIBLE.md for known reasons):"
if ! cmp -s "$WORK/A/kernel.elf" "$WORK/B/kernel.elf"; then
    echo "  kernel.elf: $(cmp -l "$WORK/A/kernel.elf" "$WORK/B/kernel.elf" | wc -l) differing bytes"
fi
if ! cmp -s "$WORK/A/axiovarn.iso" "$WORK/B/axiovarn.iso"; then
    echo "  axiovarn.iso: $(cmp -l "$WORK/A/axiovarn.iso" "$WORK/B/axiovarn.iso" | wc -l) differing bytes; differing 2048-byte sectors and byte counts:"
    cmp -l "$WORK/A/axiovarn.iso" "$WORK/B/axiovarn.iso" |
        awk '{ c[int(($1 - 1) / 2048)]++ } END { for (k in c) print k, c[k] }' |
        sort -n | awk '{ printf "    sector %s: %s bytes\n", $1, $2 }' | head -n 40
fi
if [ "$objdiff" -gt 0 ]; then
    echo "  differing objects (first 40):"
    head -n 40 "$list" | sed 's/^/    /'
fi
exit 1
