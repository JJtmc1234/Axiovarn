#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test of kernel/core/mini_cpio.c (T043, L06): real `cpio -H newc` archives plus hand-made
# malformed ones. HOST test only. Writes only under $AX_TMP. exit 0 pass, 77 skip.
set -u
cd "$(dirname "$0")/../../.." || exit 2
: "${AX_TMP:?run.sh must be started by tests/host/run-all.sh (AX_TMP unset)}"
CC=${CC:-clang}
command -v "$CC" >/dev/null 2>&1 || { echo "$CC not installed"; exit 77; }
command -v cpio >/dev/null 2>&1 || { echo "cpio not installed"; exit 77; }
T=$AX_TMP
mkdir -p "$T/root/sbin" "$T/root/etc" || exit 1
printf 'hello init\n' > "$T/root/init"
printf '\177ELF-not-really' > "$T/root/sbin/tool"
: > "$T/root/empty"
printf 'x' > "$T/root/etc/one"
mkdir "$T/root/dir"
( cd "$T/root" && find . -mindepth 1 | LC_ALL=C sort | cpio -o -H newc 2>/dev/null ) > "$T/good.cpio" || exit 1
"$CC" -DAX_HOST_TEST -std=gnu11 -Wall -Wextra -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -Ikernel/include tests/host/mini_cpio/test_mini_cpio.c kernel/core/mini_cpio.c -o "$T/t" || exit 1
"$T/t" "$T/good.cpio" "$T"
