#!/bin/sh
# SPDX-License-Identifier: MIT
# userspace/rootfs/build.sh (owner L05-W06): build the initramfs (cpio newc).
# Called by userspace/Makefile.inc with BUILD and OUT in the environment.
#   BUILD  build dir (default build). layout.manifest sources "build/..." are
#          redirected there.
#   OUT    output image (default $BUILD/userspace/rootfs.cpio)
#   ALLOW_MISSING=1  build a partial image (loud WARNING); default is to fail.
#   AXV_TEST_MODE=1  also install an empty marker /etc/axv-test-mode; init's test
#                    mode (W08) keys on it and then runs /tests/axv-run-tests (W07).
# No root needed. Verifies the image afterwards (list, extract, content cmp).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
BUILD=${BUILD:-build}
case $BUILD in /*) ;; *) BUILD=$root/$BUILD ;; esac
OUT=${OUT:-$BUILD/userspace/rootfs.cpio}
case $OUT in /*) ;; *) OUT=$root/$OUT ;; esac
mkdir -p "$(dirname "$OUT")"
# The manifest and listing sit next to the image, so a verify of this image can never pick up the
# manifest of a different build (e.g. the other AXV_TEST_MODE).
base=${OUT%.cpio}
man=$base.manifest
lst=$base.listing
mode=0; [ "${AXV_TEST_MODE:-}" = 1 ] && mode=1
{ echo "# axv-rootfs-manifest mode=$mode"; sed -e "s|[[:space:]]build/| $BUILD/|" "$here/layout.manifest"; } > "$man"
if [ "$mode" = 1 ]; then
    : > "$base.testmode"
    echo "file /etc/axv-test-mode 0644 $base.testmode" >> "$man"
fi
flag=; [ "${ALLOW_MISSING:-}" = 1 ] && flag=--allow-missing
python3 "$here/mkrootfs.py" --manifest "$man" --root "$root" --out "$OUT" --listing "$lst" $flag
sh "$here/verify.sh" "$OUT" "$root" "$man"
