#!/bin/sh
# SPDX-License-Identifier: MIT
set -e
# Core dumps are forbidden: never abort on sanitizer errors; test binaries also set PR_SET_DUMPABLE=0 (nodump.h).
unset ASAN_OPTIONS UBSAN_OPTIONS MSAN_OPTIONS
cd "$(dirname "$0")/../.."
B=${AX_TEST_TMP:-$HOME/.cache/axiovarn}; mkdir -p "$B" || exit 2
d=$(mktemp -d "$B/klogsmoke.XXXXXX") || exit 2
trap 'rm -rf "$d"' EXIT
${CC:-cc} -Wall -Wextra -Werror -fsanitize=address,undefined -Ikernel/include \
  tests/klog/core_smoke.c kernel/log/klog_core.c -o "$d/core_smoke"
"$d/core_smoke"
