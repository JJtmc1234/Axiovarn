#!/bin/sh
# SPDX-License-Identifier: MIT
# Host tests for kernel/log/klog_core.c. Not a QEMU test.
set -e
# Core dumps are forbidden: never abort on sanitizer errors; test binaries also set PR_SET_DUMPABLE=0 (nodump.h).
unset ASAN_OPTIONS UBSAN_OPTIONS MSAN_OPTIONS
cd "$(dirname "$0")/../.."
B=${AX_TEST_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$B" || exit 2
d=$(mktemp -d "$B/klog.XXXXXX") || exit 2
trap 'rm -rf "$d"' EXIT
${CC:-cc} -std=gnu11 -Wall -Wextra -g -fsanitize=address,undefined -Ikernel/include \
  tests/klog/host_test.c kernel/log/klog_core.c -o "$d/klog_host_test"
"$d/klog_host_test"
