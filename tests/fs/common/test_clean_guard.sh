#!/bin/sh
# SPDX-License-Identifier: MIT
# Proves a tests/fs Makefile's `clean` obeys the build-owner marker: usage: test_clean_guard.sh MAKEFILE_DIR
# 1. BUILD without the marker (a stranger's directory with a file in it): clean must fail and leave it alone.
# 2. BUILD with the marker: clean removes it. Uses its own mktemp -d subdirectory and removes only that.
set -eu
dir=$1
base=${AXIOVARN_FS_CACHE:-$HOME/.cache/axiovarn}
mkdir -p "$base"
t=$(mktemp -d -p "$base" clean-guard.XXXXXX)
trap 'rm -rf -- "$t"' EXIT
fail=0
mkdir "$t/stranger"; echo keep > "$t/stranger/precious"
if make -C "$dir" clean BUILD="$t/stranger" >/dev/null 2>&1; then echo "FAIL: clean succeeded without marker"; fail=1; fi
[ -f "$t/stranger/precious" ] || { echo "FAIL: clean removed an unmarked directory"; fail=1; }
mkdir "$t/mine"; touch "$t/mine/.axiovarn-build-owned"; echo x > "$t/mine/obj"
make -C "$dir" clean BUILD="$t/mine" >/dev/null 2>&1 || { echo "FAIL: clean refused a marked directory"; fail=1; }
[ ! -e "$t/mine" ] || { echo "FAIL: clean left a marked directory"; fail=1; }
[ "$fail" = 0 ] && echo "clean guard ($dir): ok"
exit $fail
