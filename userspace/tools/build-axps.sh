#!/bin/sh
# SPDX-License-Identifier: MIT
# Build axps against Axiovarn's musl (static) as build/userspace/tools/ps, and
# run its host test against a MOCK kernel. Usage: build-axps.sh [--test-only]
# Needs the musl sysroot (userspace/musl/build.sh). HOST-TESTED against a mock only.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
BUILD=${BUILD:-build}; case $BUILD in /*) ;; *) BUILD=$root/$BUILD ;; esac
CC=${CC:-clang}
T=$BUILD/userspace/tools; S=${SYSROOT:-$BUILD/userspace/musl/sysroot}
mkdir -p "$T"
cc -std=c11 -Wall -Wextra -Werror -DAXPS_HOSTTEST -I"$root/kernel/include" -o "$T/axps-hosttest" "$here/axps.c"
"$T/axps-hosttest"
[ "${1:-}" = --test-only ] && exit 0
[ -s "$S/lib/libc.a" ] || { echo "no musl at $S" >&2; exit 1; }
"$CC" --target=x86_64-unknown-linux-musl -nostdinc -isystem "$S/include" -isystem "$("$CC" -print-resource-dir)/include" \
  -I"$root/kernel/include" -std=c11 -Wall -Wextra -Os -fno-pie -fno-stack-protector -static -nostdlib \
  "$S/lib/crt1.o" "$S/lib/crti.o" "$here/axps.c" -L"$S/lib" -lc "$S/lib/crtn.o" -o "$T/ps"
file "$T/ps"
