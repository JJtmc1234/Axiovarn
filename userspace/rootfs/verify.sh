#!/bin/sh
# SPDX-License-Identifier: MIT
# Host verification: list + extract the image (as the current user, no root) and
# compare every regular file to its source. Usage: verify.sh <initramfs.cpio> [repo-root] [manifest]
set -eu
img=${1:?image}; case $img in /*) ;; *) img=$PWD/$img ;; esac; root=${2:-$(cd "$(dirname "$0")/../.." && pwd)}
man=${3:-$(dirname "$0")/layout.manifest}
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT
echo "== listing"; cpio -itv < "$img" 2>&1
echo "== extract (device nodes need root and are skipped here)"
(cd "$d" && cpio -idm --no-absolute-filenames < "$img" 2>&1 | tail -1)
echo "== required paths"
req="sbin/init bin/sh etc/passwd"; [ "${ALLOW_MISSING:-}" = 1 ] && req=etc/passwd
for p in $req; do [ -x "$d/$p" ] || [ -f "$d/$p" ] && echo "ok $p" || { echo "FAIL $p"; exit 1; }; done
echo "== license notices"
for n in NOTICES SOURCES musl-COPYRIGHT musl-third-party.txt dash-COPYING toybox-LICENSE; do
  [ -s "$d/usr/share/licenses/$n" ] || { echo "FAIL missing or empty /usr/share/licenses/$n"; exit 1; }
done
grep -q 'Permission is hereby granted' "$d/usr/share/licenses/musl-COPYRIGHT" || { echo "FAIL musl-COPYRIGHT has no license text"; exit 1; }
grep -q 'Poul-Henning Kamp' "$d/usr/share/licenses/musl-third-party.txt" || { echo "FAIL Kamp MD5 notice missing"; exit 1; }
grep -q 'Nicholas J. Kain' "$d/usr/share/licenses/musl-third-party.txt" || { echo "FAIL Kain x86_64 asm notice missing"; exit 1; }
echo "ok notices"
echo "== test runner and test mode marker"
if [ "${AXV_TEST_MODE:-}" = 1 ] || [ "${ALLOW_MISSING:-}" != 1 ]; then
  [ -x "$d/tests/axv-run-tests" ] || { echo "FAIL /tests/axv-run-tests missing or not executable"; exit 1; }
  [ "$(head -c4 "$d/tests/axv-run-tests" | od -An -c | tr -d ' ')" = '177ELF' ] || { echo "FAIL /tests/axv-run-tests is not an ELF"; exit 1; }
  echo "ok /tests/axv-run-tests"
fi
if [ "${AXV_TEST_MODE:-}" = 1 ]; then
  [ -f "$d/etc/axv-test-mode" ] && [ ! -s "$d/etc/axv-test-mode" ] || { echo "FAIL /etc/axv-test-mode missing or not empty"; exit 1; }
  echo "ok /etc/axv-test-mode (test mode)"
else
  [ ! -e "$d/etc/axv-test-mode" ] || { echo "FAIL /etc/axv-test-mode present without AXV_TEST_MODE=1"; exit 1; }
  echo "ok no test-mode marker (normal mode)"
fi
echo "== symlinks"
nsym=0
while read -r k path target; do
  [ "$k" = sym ] || continue
  [ -L "$d$path" ] && [ "$(readlink "$d$path")" = "$target" ] || { echo "FAIL symlink $path -> $target"; exit 1; }
  nsym=$((nsym+1))
done < "$man"
echo "ok $nsym symlinks"
echo "== content vs source"
n=0
grep -E '^(file|optfile) ' "$man" > "$d.m"
while read -r _ dst _ srcp; do
  case $srcp in /*) sp=$srcp ;; *) sp=$root/$srcp ;; esac
  [ -f "$sp" ] || continue
  if cmp -s "$sp" "$d/${dst#/}"; then echo "same $dst"; n=$((n+1)); else echo "DIFF $dst"; exit 1; fi
done < "$d.m"
rm -f "$d.m"
[ "$n" -gt 0 ] || { echo "FAIL: nothing compared"; exit 1; }
echo "VERIFY OK ($n files compared)"
