#!/bin/sh
# SPDX-License-Identifier: MIT
# Host verification of an initramfs image, as the current user (no root).
#   verify.sh <image.cpio> [repo-root (unused, kept for old callers)] [manifest]
# The manifest defaults to the one build.sh wrote NEXT TO the image (<image minus .cpio>.manifest),
# and its entry listing to <same prefix>.listing. There is no fallback to layout.manifest: if they
# are missing, verification fails. The manifest's first line records the mode (# axv-rootfs-manifest
# mode=0|1); if AXV_TEST_MODE is set and disagrees, verification refuses.
# It FAILS if the image's entry set differs from the listing, if the counts differ, or if any
# packed file differs from its source. It always prints what it compared and from which manifest.
set -eu
img=${1:?usage: verify.sh <image.cpio> [repo-root] [manifest]}
case $img in /*) ;; *) img=$PWD/$img ;; esac
base=${img%.cpio}
man=${3:-$base.manifest}
case $man in /*) ;; *) man=$PWD/$man ;; esac
lst=${man%.manifest}.listing
fail() { echo "FAIL $*"; exit 1; }
[ -f "$img" ] || fail "no such image: $img"
[ -f "$man" ] || fail "no manifest $man (build.sh writes it next to the image; or pass it as the 3rd argument)"
[ -f "$lst" ] || fail "no listing $lst (written by build.sh together with the manifest)"
hdr=$(sed -n '1p' "$man")
case $hdr in
  '# axv-rootfs-manifest mode='[01]) mode=${hdr##*=} ;;
  *) fail "manifest $man has no '# axv-rootfs-manifest mode=0|1' header line" ;;
esac
if [ -n "${AXV_TEST_MODE:-}" ]; then
  want=0; [ "$AXV_TEST_MODE" = 1 ] && want=1
  [ "$want" = "$mode" ] || fail "mode mismatch: AXV_TEST_MODE=$AXV_TEST_MODE but $man was built with mode=$mode"
fi
echo "== verifying $img"
echo "   manifest $man (mode=$mode)"
echo "   listing  $lst"
w=$(mktemp -d); d=$w/x; mkdir "$d"; trap 'chmod -R u+rwx "$w" 2>/dev/null; rm -rf "$w"' EXIT
echo "== listing"; cpio -itv < "$img" 2>&1
echo "== extract (device nodes need root and are skipped here)"
(cd "$d" && cpio -idm --no-absolute-filenames < "$img" 2>&1 | tail -1)

echo "== entry set vs listing"
lhdr=$(sed -n '1p' "$lst")
case $lhdr in '# axv-rootfs-listing entries='*' files='*) ;; *) fail "listing $lst has no header" ;; esac
want_entries=${lhdr#*entries=}; want_entries=${want_entries%% *}
want_files=${lhdr##*files=}
cpio -it --quiet < "$img" | sed -e 's|^\./||' -e 's|^\.$||' | sort > "$w/img"          # '' is the root dir
sed -n '2,$p' "$lst" | awk '{p=$2; sub(/^\//,"",p); print p}' | sort > "$w/lst"
n_img=$(cpio -it --quiet < "$img" | wc -l)
[ "$n_img" = "$want_entries" ] || fail "image holds $n_img entries but the listing/manifest says $want_entries"
if ! diff "$w/img" "$w/lst" > "$w/diff"; then echo "image and listing differ:"; head -20 "$w/diff"; fail "entry sets differ"; fi
n_reg=$(find "$d" -type f | wc -l)
echo "ok $n_img entries, listing agrees"

echo "== required paths"
req="sbin/init bin/sh etc/passwd"; [ "${ALLOW_MISSING:-}" = 1 ] && req=etc/passwd
for p in $req; do [ -x "$d/$p" ] || [ -f "$d/$p" ] && echo "ok $p" || fail "$p"; done
echo "== license notices"
for n in NOTICES SOURCES musl-COPYRIGHT musl-third-party.txt dash-COPYING toybox-LICENSE; do
  [ -s "$d/usr/share/licenses/$n" ] || fail "missing or empty /usr/share/licenses/$n"
done
grep -q 'Permission is hereby granted' "$d/usr/share/licenses/musl-COPYRIGHT" || fail "musl-COPYRIGHT has no license text"
grep -q 'Poul-Henning Kamp' "$d/usr/share/licenses/musl-third-party.txt" || fail "Kamp MD5 notice missing"
grep -q 'Nicholas J. Kain' "$d/usr/share/licenses/musl-third-party.txt" || fail "Kain x86_64 asm notice missing"
echo "ok notices"
echo "== test runner and test mode marker"
if [ "$mode" = 1 ] || [ "${ALLOW_MISSING:-}" != 1 ]; then
  [ -x "$d/tests/axv-run-tests" ] || fail "/tests/axv-run-tests missing or not executable"
  [ "$(head -c4 "$d/tests/axv-run-tests" | od -An -c | tr -d ' ')" = '177ELF' ] || fail "/tests/axv-run-tests is not an ELF"
  echo "ok /tests/axv-run-tests"
fi
if [ "$mode" = 1 ]; then
  [ -f "$d/etc/axv-test-mode" ] && [ ! -s "$d/etc/axv-test-mode" ] || fail "/etc/axv-test-mode missing or not empty"
  echo "ok /etc/axv-test-mode (test mode)"
else
  [ ! -e "$d/etc/axv-test-mode" ] || fail "/etc/axv-test-mode present in a mode=0 image"
  echo "ok no test-mode marker (normal mode)"
fi

echo "== symlinks"
nsym=0
while read -r k path _ target; do
  [ "$k" = sym ] || continue
  [ -L "$d$path" ] && [ "$(readlink "$d$path")" = "$target" ] || fail "symlink $path -> $target"
  nsym=$((nsym+1))
done < "$lst"
echo "ok $nsym symlinks"

echo "== content vs source"
n=0
while read -r k path _ src; do
  [ "$k" = file ] || continue
  [ -f "$src" ] || fail "source of $path is gone: $src"
  cmp -s "$src" "$d$path" || fail "content differs: $path (source $src)"
  n=$((n+1))
done < "$lst"
[ "$n" = "$want_files" ] || fail "compared $n files but the listing declares $want_files"
[ "$n_reg" = "$n" ] || fail "the image holds $n_reg regular files but $n were compared"
[ "$n" -gt 0 ] || fail "nothing compared"
echo "VERIFY OK ($n files compared against $lst, manifest $man, mode=$mode)"
