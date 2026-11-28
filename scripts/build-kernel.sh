#!/bin/sh
# Build build/kernel.elf from kernel/**/*.c (clang + ld.lld, freestanding).
# Usage: scripts/build-kernel.sh [make VAR=value ...]
# Overridable: CC LD CFLAGS LDFLAGS BUILD KERNEL_DIR. Writes only under $BUILD.
set -eu
cd "$(dirname "$0")/.."
command -v make  >/dev/null || { echo "error: make not found" >&2; exit 1; }
command -v "${CC:-clang}" >/dev/null || { echo "error: compiler ${CC:-clang} not found" >&2; exit 1; }
command -v "${LD:-ld.lld}" >/dev/null || { echo "error: linker ${LD:-ld.lld} not found" >&2; exit 1; }
make -f kernel/Makefile.inc "$@" kernel
echo "built ${KERNEL:-${BUILD:-build}/kernel.elf}"
