#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Build and run the S3 HOST-MODEL test. Usage: s3_build.sh [--src DIR] [--cc CC]
# DIR (default: the repo) is where kernel/net and kernel/fs are read, so the mutation script can point it at a mutated copy.
# Writes only under $AX_TMP (or a private mktemp -d under ~/.cache/axiovarn, removed on exit). Exit 0 pass, 77 skip, else fail.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../../.." && pwd)
SRC=$REPO; CC=${CC:-cc}
while [ $# -gt 0 ]; do case $1 in --src) SRC=$2; shift 2;; --cc) CC=$2; shift 2;; *) echo "bad arg $1" >&2; exit 2;; esac; done
command -v "$CC" >/dev/null 2>&1 || { echo "skip: no $CC"; exit 77; }
if [ -n "${AX_TMP:-}" ]; then PARENT=$AX_TMP; else PARENT=$HOME/.cache/axiovarn; fi
mkdir -p "$PARENT" || exit 2
OUT=$(mktemp -d "$PARENT/s3.XXXXXX") || exit 2
trap 'rm -rf "${OUT:?}"' EXIT
ulimit -c 0
INC="-I$SRC/kernel/net -I$SRC/kernel/fs/include -I$SRC/kernel/include -I$HERE -I$HERE/.."
# shellcheck disable=SC2086
"$CC" -std=gnu11 -Wall -Wextra -Werror ${AX_EXTRA_CFLAGS:-} -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DAX_HOST_TEST=1 $INC \
  "$HERE/test_s3_msg.c" "$HERE/net_host.c" "$HERE/net_host_fd.c" "$SRC"/kernel/net/sockfs.c "$SRC"/kernel/net/sock_stream.c "$SRC"/kernel/net/sock_dgram.c \
  "$SRC"/kernel/net/sock_msg.c "$SRC"/kernel/net/sock_sendrecv.c "$SRC"/kernel/fs/vfs/*.c \
  -o "$OUT/t" 2> "$OUT/cc.log" || { cat "$OUT/cc.log"; echo "build failed"; exit 3; }
timeout 120 "$OUT/t"
