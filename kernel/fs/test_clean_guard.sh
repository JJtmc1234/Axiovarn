#!/bin/sh
# SPDX-License-Identifier: MIT
# Test of the `clean` guard in a kernel/fs Makefile: usage: test_clean_guard.sh MAKEFILE_DIR BUILD_TARGET FILE...
# FILE... are build products (relative to BUILD) that BUILD_TARGET must create and `clean` must remove.
#  1. `make clean BUILD=<dir without the sentinel>` is refused (non-zero) and deletes nothing.
#  2. After a build into a fresh BUILD the sentinel exists; `clean` removes the sentinel and exactly the named
#     products, keeps every other file and the directory.
#  3. `clean` on a BUILD that does not exist succeeds.
# Scratch lives in a mktemp -d -p subdir of $AXIOVARN_SCRATCH (default ~/.cache/axiovarn/fs-tests); only that
# subdir is removed.
set -u
dir=$1; target=$2; shift 2
base=${AXIOVARN_SCRATCH:-${XDG_CACHE_HOME:-$HOME/.cache}/axiovarn/fs-tests}
mkdir -p "$base" || exit 2
work=$(mktemp -d -p "$base" cleanguard.XXXXXX) || exit 2
case $work in "$base"/cleanguard.*) trap 'rm -rf "$work"' EXIT ;; *) echo "unexpected scratch dir $work"; exit 2 ;; esac
fail=0
ok()  { printf '  ok   %s\n' "$1"; }
bad() { printf '  FAIL %s\n' "$1"; fail=1; }

mkdir "$work/foreign"; echo precious > "$work/foreign/precious"; mkdir "$work/foreign/sub"; echo p2 > "$work/foreign/sub/p2"
if make -s -C "$dir" clean BUILD="$work/foreign" >/dev/null 2>&1; then bad "clean without the sentinel was not refused"; else ok "clean without the sentinel is refused"; fi
[ -f "$work/foreign/precious" ] && [ -f "$work/foreign/sub/p2" ] && ok "nothing deleted from the foreign directory" || bad "foreign files were deleted"

make -s -C "$dir" "$target" BUILD="$work/b" >/dev/null 2>&1 || { echo "  FAIL build of $target failed"; exit 1; }
[ -f "$work/b/.axiovarn-build-owned" ] && ok "build created the sentinel" || bad "no sentinel after a build"
for f in "$@"; do [ -e "$work/b/$f" ] && ok "built $f" || bad "missing product $f"; done
echo keepme > "$work/b/other.txt"
make -s -C "$dir" clean BUILD="$work/b" >/dev/null 2>&1 && ok "clean with the sentinel succeeds" || bad "clean with the sentinel failed"
for f in "$@"; do [ -e "$work/b/$f" ] && bad "product $f survived clean" || ok "clean removed $f"; done
[ -e "$work/b/.axiovarn-build-owned" ] && bad "sentinel survived clean" || ok "clean removed the sentinel"
[ -f "$work/b/other.txt" ] && ok "clean kept the foreign file in the build dir" || bad "clean deleted a file it did not build"
make -s -C "$dir" clean BUILD="$work/never-built" >/dev/null 2>&1 && ok "clean of a missing BUILD succeeds" || bad "clean of a missing BUILD failed"
# a BUILD that is the work dir itself (has no sentinel) is refused too
if make -s -C "$dir" clean BUILD="$work" >/dev/null 2>&1; then bad "clean of an unrelated dir was not refused"; else ok "clean of an unrelated dir is refused"; fi
[ -d "$work/foreign" ] && ok "unrelated dir untouched" || bad "unrelated dir was damaged"
[ $fail -eq 0 ] && echo "clean guard: ok" || echo "clean guard: FAILED"
exit $fail
