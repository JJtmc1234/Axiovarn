#!/bin/sh
# SPDX-License-Identifier: MIT
# Build init, init_fault, init_exit7 into a directory. Usage: build.sh OUTDIR
# OUTDIR must be new or empty-or-yours; this script only overwrites the three files it makes.
# Reproducible: no build-id, fixed text address, no debug info. Prints sha256 of each.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=${1:?usage: build.sh OUTDIR}; mkdir -p "$out"
CC=${CC:-gcc}
for v in init:V_OK init_fault:V_FAULT init_exit7:V_EXIT7; do
	n=${v%%:*}; d=${v##*:}
	$CC -std=gnu11 -O2 -Wall -Wextra -Werror -D$d -static -nostdlib -ffreestanding -fno-pic -fno-pie -no-pie \
		-fno-stack-protector -fno-asynchronous-unwind-tables -fno-ident -g0 \
		-Wl,-z,noexecstack,-z,max-page-size=4096,-z,norelro,--build-id=none,-Ttext-segment=0x400000,-e,_start \
		-o "$out/$n" "$here/init.c"
	strip -s -R .comment -R .note.gnu.property "$out/$n" 2>/dev/null || true
done
( cd "$out" && sha256sum init init_fault init_exit7 )
