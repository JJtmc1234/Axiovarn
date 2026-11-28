#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Build the musl hello for the loader QEMU test from THIS checkout's sources. Nothing binary is committed.
# Usage: build-hello.sh OUTFILE   (prints the sha256 of what it built)
# Recipe: userspace/musl/{fetch,build}.sh (pinned musl from userspace/musl/VERSION, checksums + GPG verified)
# into ~/.cache/axiovarn/exec-musl (a cache, never deleted), then clang --target=x86_64-unknown-linux-musl -static against that
# sysroot (crt1/crti/crtn, libc.a) with ld.lld, from userspace/tests/hello.c.
# Network: only fetch.sh's first download. To stay offline set MUSL_TARBALL=<musl-VER.tar.gz>; it is copied
# into the fetch cache and verified by fetch.sh against the pinned sha256/sha512 before use.
set -euo pipefail
[ $# -eq 1 ] || { sed -n '3,9p' "$0" | sed 's/^# \{0,1\}//'; exit 64; }
root=$(cd "$(dirname "$0")/../../.." && pwd)
out=$(readlink -f "$1")
M=${AX_MUSL_WORK:-${AX_CACHE:-$HOME/.cache/axiovarn}/exec-musl}
case $M in /tmp/*) echo "build-hello.sh: refusing /tmp" >&2; exit 64;; esac
VER=$(cat "$root/userspace/musl/VERSION")
mkdir -p "$M/userspace/musl/dl"
if [ -n "${MUSL_TARBALL:-}" ] && [ ! -f "$M/userspace/musl/dl/musl-$VER.tar.gz" ]; then
  cp "$MUSL_TARBALL" "$M/userspace/musl/dl/musl-$VER.tar.gz"
fi
BUILD=$M "$root/userspace/musl/fetch.sh" >&2
BUILD=$M "$root/userspace/musl/build.sh" >&2
S=$M/userspace/musl/sysroot
RD=$(clang -print-resource-dir)
clang --target=x86_64-unknown-linux-musl -O2 -Wall -Wextra -fno-pie -nostdinc -isystem "$RD/include" -isystem "$S/include" \
  -c "$root/userspace/tests/hello.c" -o "$M/hello.o"
ld.lld -static -nostdlib -z norelro "$S/lib/crt1.o" "$S/lib/crti.o" "$M/hello.o" "$S/lib/libc.a" "$S/lib/crtn.o" -o "$out"
sha256sum "$out"
