#!/bin/sh
# SPDX-License-Identifier: MIT
# tests/host/run-all.sh entry for init (T010, L05-W08). HOST test of the INIT_HOSTTEST build with stand-in
# shells: it says nothing about real PID 1 in QEMU. Writes only under $AX_TMP. exit 0 pass, 77 skip.
set -u
cd "$(dirname "$0")/../../.." || exit 2
: "${AX_TMP:?run.sh must be started by tests/host/run-all.sh (AX_TMP unset)}"
CC=${CC:-clang}
command -v "$CC" >/dev/null 2>&1 || { echo "$CC not installed"; exit 77; }
[ "$(uname -m)" = x86_64 ] || { echo "init host test needs an x86-64 host"; exit 77; }
make -s -f userspace/init/Makefile.inc BUILD="$AX_TMP/b" CC="$CC" "$AX_TMP/b/userspace/init/init-hosttest" 2>&1 || exit 1
TMPDIR=$AX_TMP sh userspace/init/tests/run.sh "$AX_TMP/b/userspace/init/init-hosttest"
