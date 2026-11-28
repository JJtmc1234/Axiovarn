#!/bin/sh
# SPDX-License-Identifier: MIT
# Independent host tests for kernel/log/klog.c + klog_fmt.c. Not a QEMU test.
set -e
# Core dumps are forbidden: never abort on sanitizer errors; test binaries also set PR_SET_DUMPABLE=0 (nodump.h).
unset ASAN_OPTIONS UBSAN_OPTIONS MSAN_OPTIONS
cd "$(dirname "$0")/../.."
B=${AX_TEST_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$B" || exit 2
d=$(mktemp -d "$B/klogglueext.XXXXXX") || exit 2
trap 'rm -rf "$d"' EXIT
${CC:-cc} -std=gnu11 -Wall -Wextra -g -fsanitize=address,undefined -DKLOG_HOST -Ikernel/include \
  tests/klog/glue_ext_test.c kernel/log/klog.c kernel/log/klog_fmt.c kernel/log/klog_core.c -o "$d/glue_ext"
"$d/glue_ext"
