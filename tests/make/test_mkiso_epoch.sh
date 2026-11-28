#!/bin/sh
# SPDX-License-Identifier: MIT
# Test scripts/mkiso.sh SOURCE_DATE_EPOCH handling. Needs xorriso and limine (make doctor).
# Usage: tests/make/test_mkiso_epoch.sh      (works in a private mktemp dir under ~/.cache/axiovarn)
# Cases: (1) same epoch, different build dirs and staging times -> identical ISO sha256;
# (2) epoch unset -> files keep their staging time (no touch), build still works;
# (3) non-digit epoch -> refused before anything is built; (4) empty epoch behaves as unset.
# Exit 0 all passed, 1 a case failed, 2 tool missing. Never touches a disk device.
set -u
here=$(cd "$(dirname "$0")/../.." && pwd)
cd "$here" || exit 2   # mkiso.sh reads boot/limine.conf relative to the cwd, like make does
for t in xorriso limine sha256sum stat find; do
    command -v "$t" >/dev/null 2>&1 || { echo "SKIP: $t not found" >&2; exit 2; }
done
base=${XDG_CACHE_HOME:-$HOME/.cache}/axiovarn
mkdir -p "$base" || exit 2
tmp=$(mktemp -d "$base/mkiso-epoch.XXXXXX") || exit 2
trap 'rm -rf "${tmp:?}"' EXIT
fail=0
ok()  { echo "ok   $1"; }
bad() { echo "FAIL $1" >&2; fail=1; }

# A fake kernel is enough: mkiso.sh only stages the file.
printf 'fake kernel\n' >"$tmp/kernel.elf"
run_mk() {   # build-dir, extra env... ; quiet. make exports ISO, KERNEL, BUILD..., so clear them
    d=$1; shift
    mkdir -p "$d"
    env -u ISO -u OUT -u ISO_ROOT -u KERNEL -u BUILD -u INITRAMFS -u BOOT_TIMEOUT "$@" \
        BUILD="$d" OUT="$d/axiovarn.iso" KERNEL="$tmp/kernel.elf" \
        "$here/scripts/mkiso.sh" >"$d.log" 2>&1
}
mk() {       # like run_mk, but explains a failure
    if run_mk "$@"; then return 0; fi
    echo "mkiso.sh failed for $1, last 10 lines of its log:" >&2
    tail -n 10 "$1.log" | sed 's/^/    /' >&2
    return 1
}
sum() { sha256sum "$1" | cut -d' ' -f1; }

# (1) reproducible
mk "$tmp/a" SOURCE_DATE_EPOCH=1700000000 || bad "build a failed (see $tmp/a.log)"
sleep 2    # different staging mtimes
mk "$tmp/b" SOURCE_DATE_EPOCH=1700000000 || bad "build b failed (see $tmp/b.log)"
if [ -f "$tmp/a/axiovarn.iso" ] && [ -f "$tmp/b/axiovarn.iso" ]; then
    sa=$(sum "$tmp/a/axiovarn.iso"); sb=$(sum "$tmp/b/axiovarn.iso")
    if [ "$sa" = "$sb" ]; then ok "same epoch, two build dirs: identical sha256 $sa"; else bad "ISOs differ: $sa vs $sb"; fi
    m=$(stat -c %Y "$tmp/a/iso_root/boot/kernel.elf")
    if [ "$m" = 1700000000 ]; then ok "staged kernel mtime = epoch"; else bad "staged mtime is $m, expected 1700000000"; fi
fi

# (2) unset: no touch
mk "$tmp/c" -u SOURCE_DATE_EPOCH || bad "build c (unset) failed (see $tmp/c.log)"
m=$(stat -c %Y "$tmp/c/iso_root/boot/kernel.elf" 2>/dev/null || echo 0)
if [ "$m" -gt 1700000000 ]; then ok "epoch unset: staged mtime is the real time ($m), nothing touched"; else bad "epoch unset but mtime is $m"; fi

# (4) empty = unset
mk "$tmp/e" SOURCE_DATE_EPOCH= || bad "build e (empty) failed (see $tmp/e.log)"
m=$(stat -c %Y "$tmp/e/iso_root/boot/kernel.elf" 2>/dev/null || echo 0)
if [ "$m" -gt 1700000000 ]; then ok "epoch empty behaves as unset"; else bad "epoch empty but mtime is $m"; fi

# (3) refused values
for v in abc -1 '1700000000;x' '12 3' '@5'; do
    if run_mk "$tmp/r" SOURCE_DATE_EPOCH="$v"; then
        bad "SOURCE_DATE_EPOCH='$v' was accepted"
    elif [ -f "$tmp/r/axiovarn.iso" ] || [ -d "$tmp/r/iso_root" ]; then
        bad "SOURCE_DATE_EPOCH='$v' refused but build output exists"
    else
        ok "SOURCE_DATE_EPOCH='$v' refused before building"
    fi
    rm -rf "${tmp:?}/r" "${tmp:?}/r.log"
done

exit "$fail"
