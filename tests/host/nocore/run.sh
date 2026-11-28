#!/bin/sh
# SPDX-License-Identifier: MIT
# Negative control for nocore.h: builds a tiny test that asserts PR_GET_DUMPABLE == 0 (no crash involved).
here=$(cd "$(dirname "$0")" && pwd -P)
: "${AX_TMP:?AX_TMP not set (run via tests/host/run-all.sh)}"
CC=${CC:-gcc}
command -v "$CC" >/dev/null 2>&1 || { echo "$CC not installed"; exit 77; }
$CC -std=gnu11 -Wall -Wextra -Werror -O1 -o "$AX_TMP/test_nocore" "$here/test_nocore.c" || exit 1
"$AX_TMP/test_nocore"
