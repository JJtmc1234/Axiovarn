#!/bin/sh
# SPDX-License-Identifier: MIT
# Host tests for kernel/log/klog_fmt.c flag handling. Not a QEMU test. No crash signals,
# no core dumps (the test sets PR_SET_DUMPABLE 0 in a constructor).
set -e
unset ASAN_OPTIONS UBSAN_OPTIONS
cd "$(dirname "$0")/../.."
B=${AX_TEST_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$B" || exit 2
d=$(mktemp -d "$B/klogfmt.XXXXXX") || exit 2
trap 'rm -rf "$d"' EXIT
${CC:-cc} -std=gnu11 -Wall -Wextra -Wno-format -Wno-format-security -g -fsanitize=address,undefined -Ikernel/include \
  tests/klog/fmt_test.c kernel/log/klog_fmt.c -o "$d/fmt"
"$d/fmt"
