#!/bin/sh
# SPDX-License-Identifier: MIT
# Build the 512-byte boot-sector fixtures into ${1:-tests/boot/fixtures/out}.
# Needs only GNU binutils (as, ld, objcopy). No nasm, no root, no disk access.
# Output: <name>.img (exactly 512 bytes, ends 55 AA), one per fixture.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
out=${1:-$here/out}
mkdir -p "$out"
build() {  # build <case-number> <name>
    as --32 --defsym CASE="$1" -o "$out/$2.o" "$here/fixtures.S"
    ld -m elf_i386 -Ttext 0x7C00 -e _start -o "$out/$2.elf" "$out/$2.o"
    objcopy -O binary -j .text "$out/$2.elf" "$out/$2.img"
    size=$(wc -c < "$out/$2.img")
    [ "$size" -eq 512 ] || { echo "build.sh: $2.img is $size bytes, want 512" >&2; exit 1; }
    rm -f "$out/$2.o" "$out/$2.elf"
}
build 1 pass
build 2 fail
build 3 skip
build 4 no-end
build 5 hang
build 6 triple-fault
build 7 partial
build 8 badcount
build 9 exit-ok
build 10 exit-fail
build 11 panic-exit
build 12 hello-exit
set -- "$out"/*.img
echo "built $# fixtures in $out"
