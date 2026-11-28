#!/bin/sh
# SPDX-License-Identifier: MIT
# One-file cpio newc archive. Usage: mkcpio.sh FILE OUT.cpio [NAME]   (NAME default: init)
# Writes only OUT.cpio. Entry: regular file mode 0100755, uid/gid 0, nlink 1, mtime 0.
set -eu
f=${1:?usage: mkcpio.sh FILE OUT.cpio [NAME]}; out=${2:?}; name=${3:-init}
size=$(wc -c < "$f"); nlen=$((${#name} + 1))
hdr() { printf '070701%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X' "$@"; }
pad() { n=$(( (4 - $1 % 4) % 4 )); [ "$n" -gt 0 ] && head -c "$n" /dev/zero; return 0; }
{
	hdr 1 $((0100755)) 0 0 1 0 "$size" 0 0 0 0 "$nlen" 0
	printf '%s\0' "$name"; pad $((110 + nlen))
	cat "$f"; pad "$size"
	hdr 0 0 0 0 1 0 0 0 0 0 0 11 0
	printf 'TRAILER!!!\0'; pad $((110 + 11))
} > "$out"
