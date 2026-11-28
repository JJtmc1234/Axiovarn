#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test for the userspace dmesg formatter (not QEMU). Scratch: private mktemp -d under ${AX_TEST_TMP:-~/.cache/axiovarn}.
cd "$(dirname "$0")/../../.." || exit 2
B=${AX_TEST_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$B" || exit 2
T=$(mktemp -d "$B/jfmt.XXXXXX") || exit 2
unset ASAN_OPTIONS UBSAN_OPTIONS MSAN_OPTIONS
trap 'rm -rf "$T"' EXIT
${CC:-clang} -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined \
  tests/host/dmesg-tool/test_jfmt.c userspace/dmesg/jfmt.c -o "$T/t" && "$T/t"
