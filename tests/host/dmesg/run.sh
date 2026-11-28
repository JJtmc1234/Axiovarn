#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test for dmesg (not QEMU). Scratch: private mktemp -d under ${AX_TEST_TMP:-~/.cache/axiovarn}.
cd "$(dirname "$0")/../../.." || exit 2
B=${AX_TEST_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$B" || exit 2
T=$(mktemp -d "$B/dmesg.XXXXXX") || exit 2
unset ASAN_OPTIONS UBSAN_OPTIONS MSAN_OPTIONS
trap 'rm -rf "$T"' EXIT
${CC:-clang} -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined -Ikernel/include \
  tests/host/dmesg/test_dmesg.c kernel/log/dmesg.c kernel/log/klog_core.c -o "$T/t" && "$T/t"
