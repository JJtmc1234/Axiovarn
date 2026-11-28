#!/bin/sh
# SPDX-License-Identifier: MIT
# Host tests for the kernel RNG (T020). Evidence: host-tested, no QEMU.
# Contract: exit 0 pass, 77 skip (random.c/random.h or compiler missing), anything else fail.
# Test binaries disable core dumps (nodump.h, ulimit -c 0). Writes only under $AX_TMP (else ~/.cache/axiovarn/rng-tests), never /tmp. Removes its own subdir on exit.
# AX_RANDOM_SRC overrides the core source (default kernel/core/random.c).
# AX_RANDOM_INC overrides the include dir (default kernel/include).
cd "$(dirname "$0")/../../.." || exit 2
SRC=${AX_RANDOM_SRC:-kernel/core/random.c}
INC=${AX_RANDOM_INC:-kernel/include}
CC=${CC:-clang}
if [ ! -f "$SRC" ] || [ ! -f "$INC/ax/random.h" ] || ! command -v "$CC" >/dev/null 2>&1; then
  echo "SKIP: $SRC, $INC/ax/random.h or $CC not available"
  exit 77
fi
BASE=${AX_TMP:-$HOME/.cache/axiovarn/rng-tests}
mkdir -p "$BASE" || exit 2
T=$(mktemp -d "$BASE/random.XXXXXX") || exit 2
trap 'rm -rf "$T"' EXIT
rc=0
ulimit -c 0 2>/dev/null  # belt and braces with nodump.h
for V in "-O0" "-O2" "-O2 -fsanitize=address,undefined -fno-sanitize-recover=all"; do
  $CC -std=gnu11 $V -Wall -Wextra -Werror -I"$INC" \
    tests/host/random/test_random.c "$SRC" -o "$T/t" || exit 1
  echo "== build: $V"
  "$T/t" || rc=1
done
# Separate build with counting RNG_LOCK/RNG_UNLOCK hooks forced into random.c
for V in "-O0" "-O2 -fsanitize=address,undefined -fno-sanitize-recover=all"; do
  $CC -std=gnu11 $V -Wall -Wextra -Werror -I"$INC" -include tests/host/random/lock_hook.h \
    tests/host/random/test_lock.c "$SRC" -o "$T/l" || exit 1
  echo "== lock-hook build: $V"
  "$T/l" || rc=1
done
# ax_rng_getrandom
for V in "-O0" "-O2 -fsanitize=address,undefined -fno-sanitize-recover=all"; do
  $CC -std=gnu11 $V -Wall -Wextra -Werror -I"$INC" \
    tests/host/random/test_getrandom.c "$SRC" -o "$T/g" || exit 1
  echo "== getrandom build: $V"
  "$T/g" || rc=1
done
# RNG_LOCK default selection (preprocessor only). 77 here means "random_lock.h not present yet": not a failure.
tests/host/random/check_lock_default.sh; lrc=$?
[ "$lrc" -eq 0 ] || [ "$lrc" -eq 77 ] || rc=1
exit $rc
