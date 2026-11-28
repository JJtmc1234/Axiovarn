#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Build and run the S2 HOST-MODEL test. Usage: s2_build.sh [--src DIR] [--cc CC] [--stub DIR]
# DIR (default: the repo) is where kernel/net and kernel/fs are read, so the mutation script can point it at a mutated copy.
# Writes only under $AX_TMP (or a private mktemp -d under ~/.cache/axiovarn). Exit 0 pass, 77 skip, else fail.
set -u
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../../.." && pwd)
SRC=$REPO; CC=${CC:-cc}; STUB=""
while [ $# -gt 0 ]; do case $1 in --src) SRC=$2; shift 2;; --cc) CC=$2; shift 2;; --stub) STUB=$2; shift 2;; *) echo "bad arg $1" >&2; exit 2;; esac; done
command -v "$CC" >/dev/null 2>&1 || { echo "skip: no $CC"; exit 77; }
if [ -n "${AX_TMP:-}" ]; then OUT=$(mktemp -d "$AX_TMP/s2.XXXXXX"); else mkdir -p "$HOME/.cache/axiovarn"; OUT=$(mktemp -d "$HOME/.cache/axiovarn/s2.XXXXXX"); fi
trap 'rm -rf "${OUT:?}"' EXIT
INC="-I$SRC/kernel/net -I$SRC/kernel/fs/include -I$SRC/kernel/include -I$HERE -I$HERE/.."
[ -n "$STUB" ] && INC="$INC -I$STUB"
# Leaks are checked by the harness allocator counter (net_host_allocs_live); LeakSanitizer is off so a deliberately leaking
# mutant is killed by a check (exit 1), not by the sanitizer exit code.
export ASAN_OPTIONS="detect_leaks=0${ASAN_OPTIONS:+:$ASAN_OPTIONS}"
# shellcheck disable=SC2086
"$CC" -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DAX_HOST_TEST=1 $INC \
  "$HERE/test_s2_dgram.c" ${NETHOST:-$HERE/net_host.c} "$SRC"/kernel/net/sockfs.c "$SRC"/kernel/net/sock_stream.c "$SRC"/kernel/net/sock_dgram.c "$SRC"/kernel/fs/vfs/*.c \
  -o "$OUT/t" 2> "$OUT/cc.log" || { cat "$OUT/cc.log"; echo "build failed"; exit 1; }
timeout 120 "$OUT/t"
