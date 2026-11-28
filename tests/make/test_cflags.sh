#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# CFLAGS is APPENDED to, never replaced: user CFLAGS (command line or environment), the kernel's own flags and
# AX_CONFIG_CFLAGS all reach the compile line the (stub) kernel rule records in <builddir>/cflags.log.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
SBR=$(realpath "$SB")
mk iso CFLAGS='-O2 -DUSER_FLAG=1'
assert_rc_zero "make iso CFLAGS=... exits 0" $RC
l=$(cat "$SB/build/cflags.log" 2>/dev/null)
assert_contains "command-line CFLAGS reaches the compile line" "$l" "-O2 -DUSER_FLAG=1"
assert_contains "kernel flag still present next to user CFLAGS" "$l" "-DKERNEL_STUB"
assert_contains "AX_CONFIG_CFLAGS -I<build>/generated present" "$l" "-Ibuild/generated"
assert_contains "AX_CONFIG_CFLAGS -include ax/autoconf.h present" "$l" "-include ax/autoconf.h"
assert_not_contains "no boot-test flag in the normal build" "$l" "AX_BOOT_TEST"
rm -rf "$SB/build"; : > "$LOG"
OUT=$(cd "$SB" && STUB_LOG=$LOG CFLAGS='-DENV_FLAG=1' make iso 2>&1); RC=$?
assert_rc_zero "CFLAGS from the environment: make iso" $RC
assert_contains "environment CFLAGS reaches the compile line" "$(cat "$SB/build/cflags.log")" "-DENV_FLAG=1"
rm -rf "$SB/build"; mk iso; l=$(cat "$SB/build/cflags.log")
assert_contains "no CFLAGS given: kernel flag present" "$l" "-DKERNEL_STUB"
# make test: separate build in build/test gets user CFLAGS AND TEST_CFLAGS AND the kernel/config flags
rm -rf "$SB/build"; mk test CFLAGS='-O2 -DUSER_FLAG=1'
assert_rc_zero "make test CFLAGS=... exits 0" $RC
t=$(cat "$SB/build/test/cflags.log" 2>/dev/null)
assert_contains "test build keeps user CFLAGS" "$t" "-O2 -DUSER_FLAG=1"
assert_contains "test build adds TEST_CFLAGS default -DAX_BOOT_TEST=1" "$t" "-DAX_BOOT_TEST=1"
assert_contains "test build keeps the kernel flag" "$t" "-DKERNEL_STUB"
assert_contains "test build config include path is its own dir" "$t" "-Ibuild/test/generated"
[ ! -e "$SB/build/cflags.log" ] && pass "normal build untouched by make test" || fail "make test also built the normal kernel"
rm -rf "$SB/build"; mk test CFLAGS='-DUSER_FLAG=1' TEST_CFLAGS='-DMY_TEST=1'
t=$(cat "$SB/build/test/cflags.log")
assert_contains "TEST_CFLAGS override is used" "$t" "-DMY_TEST=1"
assert_not_contains "TEST_CFLAGS override replaces the default" "$t" "AX_BOOT_TEST"
assert_contains "user CFLAGS kept with TEST_CFLAGS override" "$t" "-DUSER_FLAG=1"
finish
