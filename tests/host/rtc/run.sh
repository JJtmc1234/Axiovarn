#!/bin/sh
# SPDX-License-Identifier: MIT
# MOCK host test for the RTC driver.
# Scratch: a private mktemp dir under ${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}, removed on exit. Never /tmp.
set -e
root=$(cd "$(dirname "$0")/../../.." && pwd)
base=${AX_CACHE:-$HOME/.cache/axiovarn/host-tests}
mkdir -p "$base"
out=$(mktemp -d "$base/rtc.XXXXXX")
trap 'rm -rf "$out"' EXIT INT TERM
export ASAN_OPTIONS="${ASAN_OPTIONS:+$ASAN_OPTIONS:}abort_on_error=0"; export UBSAN_OPTIONS="${UBSAN_OPTIONS:+$UBSAN_OPTIONS:}abort_on_error=0"   # exit with a status, never SIGABRT
clang -std=gnu11 -include "$root/tests/host/axnodump.h" -D_GNU_SOURCE -DAX_RTC_HOST -Wall -Wextra -Werror -fsanitize=address,undefined \
  -I"$root/kernel/include" -I"$root/tests/host/rtc" \
  "$root/kernel/drivers/rtc/rtc.c" "$root/kernel/drivers/rtc/rtc_decode.c" \
  "$root/tests/host/rtc/test_rtc.c" -o "$out/test_rtc"
# year window: default floor and an overridden floor
for fl in "" "-DAX_RTC_YEAR_FLOOR=2000"; do
  clang -std=gnu11 -include "$root/tests/host/axnodump.h" -D_GNU_SOURCE $fl -Wall -Wextra -Werror -I"$root/kernel/include" \
    "$root/kernel/drivers/rtc/rtc_decode.c" "$root/tests/host/rtc/test_floor.c" -o "$out/test_floor"
  "$out/test_floor"
done
# the floor must be rejected outside 2000..2200 at compile time
if clang -std=gnu11 -DAX_RTC_YEAR_FLOOR=1999 -I"$root/kernel/include" -fsyntax-only \
     "$root/kernel/drivers/rtc/rtc_decode.c" 2>/dev/null; then
  echo "FAIL: floor 1999 was accepted"; exit 1
fi
echo "MOCK: floor 1999 rejected at compile time"
"$out/test_rtc"
# year window: default floor and an overridden floor
for fl in "" "-DAX_RTC_YEAR_FLOOR=2000"; do
  clang -std=gnu11 -include "$root/tests/host/axnodump.h" -D_GNU_SOURCE $fl -Wall -Wextra -Werror -I"$root/kernel/include" \
    "$root/kernel/drivers/rtc/rtc_decode.c" "$root/tests/host/rtc/test_floor.c" -o "$out/test_floor"
  "$out/test_floor"
done
# the floor must be rejected outside 2000..2200 at compile time
if clang -std=gnu11 -DAX_RTC_YEAR_FLOOR=1999 -I"$root/kernel/include" -fsyntax-only \
     "$root/kernel/drivers/rtc/rtc_decode.c" 2>/dev/null; then
  echo "FAIL: floor 1999 was accepted"; exit 1
fi
echo "MOCK: floor 1999 rejected at compile time"
