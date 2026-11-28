#!/bin/sh
# SPDX-License-Identifier: MIT
# Place the built test binaries where W06's rootfs manifest expects them:
#   $BUILD/userspace/tests/<name>   (layout.manifest: glob /tests 0755 build/userspace/tests)
# The cpio then carries them as /tests/<name>. Only static ELF executables are
# placed; anything else is refused. Does not build; run `make` first.
# Env: SRC=dir with built tests (default: build-musl if present, else build),
#      BUILD=top build dir (default: <repo>/build).
# HOST-TESTED (file placement + ELF check). In-QEMU run: NOT TESTED.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
BUILD=${BUILD:-$root/build}; case $BUILD in /*) ;; *) BUILD=$root/$BUILD ;; esac
SRC=${SRC:-}
if [ -z "$SRC" ]; then if [ -d "$here/build-musl" ]; then SRC=$here/build-musl; else SRC=$here/build; fi; fi
DEST=$BUILD/userspace/tests
TESTS="hello argv_env malloc_free string errno_test stdio axv-run-tests"
for t in $TESTS; do
	f=$SRC/$t
	[ -x "$f" ] || { echo "place.sh: missing $f (run make)" >&2; exit 1; }
	# ELF magic, ET_EXEC(2) at offset 16, no PT_INTERP (static)
	[ "$(head -c4 "$f" | od -An -c | tr -d ' ')" = '177ELF' ] || { echo "place.sh: $f not ELF" >&2; exit 1; }
	[ "$(od -An -tu1 -j16 -N1 "$f" | tr -d ' ')" = 2 ] || { echo "place.sh: $f not ET_EXEC (non-PIE static expected)" >&2; exit 1; }
	if readelf -lW "$f" | rg -q INTERP; then echo "place.sh: $f is dynamic" >&2; exit 1; fi
done
# Never delete DEST (it may be caller-owned): create it if needed and overwrite
# only the files this script installs.
mkdir -p "$DEST"
for t in $TESTS; do install -m 0755 "$SRC/$t" "$DEST/$t"; done
echo "place.sh: placed $(echo $TESTS | wc -w) tests in $DEST"
ls -l "$DEST"
