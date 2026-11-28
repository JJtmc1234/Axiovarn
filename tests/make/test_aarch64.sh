#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# make/aarch64.mk (T041): goals aarch64 and test-aarch64 delegate to tests/aarch64/run.sh (a STUB here), are isolated from the
# x86-64 build, and are never part of iso/test/all. Owner: L14-W09. Runs against stubs only (no clang, no QEMU).
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
SBR=$(realpath "$SB")
if [ ! -f "$AX_ROOT/make/aarch64.mk" ]; then fail "make/aarch64.mk exists in the tree (owner L14-W09)"; finish; exit 1; fi
mkdir -p "$SB/tests/aarch64"; make_stub "$SB/tests/aarch64/run.sh" a64run a64
a64() { grep -c '^a64run ' "$LOG"; }

# --- goals delegate with the right arguments and ABSOLUTE paths
: > "$LOG"; mk aarch64
assert_rc_zero "make aarch64 exits 0" $RC
assert_eq "make aarch64 called the runner once" 1 "$(a64)"
l=$(grep '^a64run ' "$LOG")
assert_contains "aarch64 passes --build-only" "$l" "args=[--build-only]"
: > "$LOG"; mk test-aarch64 AARCH64_QEMU=true
assert_rc_zero "make test-aarch64 exits 0 (emulator present)" $RC
assert_eq "make test-aarch64 called the runner once" 1 "$(a64)"
assert_contains "test-aarch64 passes no arguments" "$(grep '^a64run ' "$LOG")" "args=[]"
# AARCH64_BUILD/AXV_BUILD reach the runner as absolute paths (checked through an env-printing stub)
cat > "$SB/tests/aarch64/run.sh" <<'STUB'
#!/bin/sh
printf 'a64env BUILD=%s AARCH64_BUILD=%s CC=%s\n' "$AXV_BUILD" "$AARCH64_BUILD" "${CC-unset}" >> "$STUB_LOG"
STUB
chmod +x "$SB/tests/aarch64/run.sh"
: > "$LOG"; mk aarch64
e=$(grep '^a64env ' "$LOG")
assert_contains "AXV_BUILD is absolute" "$e" "BUILD=$SBR/build "
assert_contains "AARCH64_BUILD defaults to <BUILD>/aarch64, absolute" "$e" "AARCH64_BUILD=$SBR/build/aarch64 "
: > "$LOG"; mk aarch64 BUILD=out
assert_contains "BUILD=out moves AARCH64_BUILD to out/aarch64" "$(grep '^a64env ' "$LOG")" "AARCH64_BUILD=$SBR/out/aarch64 "
: > "$LOG"; mk aarch64 AARCH64_BUILD=elsewhere/a64
assert_contains "AARCH64_BUILD override reaches the runner" "$(grep '^a64env ' "$LOG")" "AARCH64_BUILD=$SBR/elsewhere/a64 "
make_stub "$SB/tests/aarch64/run.sh" a64run a64

# --- emulator missing: loud SKIPPED, exit 0, runner NOT called
: > "$LOG"; mk test-aarch64 AARCH64_QEMU=no-such-qemu-for-w09
assert_rc_zero "missing emulator: make test-aarch64 exits 0" $RC
assert_contains "missing emulator prints the SKIPPED line" "$OUT" "make test-aarch64: SKIPPED (qemu-system-aarch64 not found)"
assert_eq "missing emulator: runner not called" 0 "$(a64)"
# --- missing runner is an error, not a skip or a pass
rm -f "$SB/tests/aarch64/run.sh"
: > "$LOG"; mk aarch64; assert_rc_nonzero "missing runner: make aarch64 fails" $RC
assert_contains "missing runner: 'not yet available'" "$OUT" "not yet available: tests/aarch64/run.sh does not exist"
mk test-aarch64 AARCH64_QEMU=true; assert_rc_nonzero "missing runner: make test-aarch64 fails" $RC
assert_contains "missing runner (test): 'not yet available'" "$OUT" "not yet available"
make_stub "$SB/tests/aarch64/run.sh" a64run a64
# --- runner failure passes through, never turned into success
: > "$LOG"; mk_env STUB_RC_a64=3 -- test-aarch64 AARCH64_QEMU=true
assert_rc_nonzero "runner status 3: make test-aarch64 fails" $RC
assert_contains "runner status is named" "$OUT" "exited with status 3"
mk_env STUB_RC_a64=1 -- aarch64; assert_rc_nonzero "runner status 1: make aarch64 fails" $RC
# 77 from the runner is NOT mapped to success here (the SKIP rule lives in the recipe, before the runner)
mk_env STUB_RC_a64=77 -- test-aarch64 AARCH64_QEMU=true; assert_rc_nonzero "runner status 77 is not silently a pass" $RC

# --- isolation from the x86-64 build
# fresh private sandbox (lib.sh ax_mktemp_into; removed by lib.sh at exit) instead of deleting build/ in the old one
new_sandbox || { finish; exit 1; }
SBR=$(realpath "$SB"); mkdir -p "$SB/tests/aarch64"; make_stub "$SB/tests/aarch64/run.sh" a64run a64
mk aarch64
[ ! -e "$SB/build/config.mk" ] && [ ! -e "$SB/build/generated" ] && pass "with a .config present, make aarch64 does not generate x86 config.mk/autoconf.h" || fail "make aarch64 created x86 config files"
mk test-aarch64 AARCH64_QEMU=true
[ ! -e "$SB/build/config.mk" ] && [ ! -e "$SB/build/generated" ] && pass "with a .config present, make test-aarch64 does not generate x86 config.mk/autoconf.h" || fail "make test-aarch64 created x86 config files"
rm -f "$SB/.config"; : > "$LOG"
mk aarch64; assert_rc_zero "no .config: make aarch64 exits 0" $RC
assert_not_contains "no .config: no 'no .config' / 'defconfig' error for aarch64" "$OUT" "defconfig"
mk test-aarch64 AARCH64_QEMU=true; assert_rc_zero "no .config: make test-aarch64 exits 0" $RC
assert_not_contains "no .config: no config error for test-aarch64" "$OUT" ".config"
echo 'CONFIG_STUB=y' > "$SB/.config"
# x86 goals: the dry-run of iso and test is byte-identical with and without make/aarch64.mk and its include
: > "$LOG"; mk -n iso; mk -n test   # warm-up: make regenerates generated files once, even under -n
mk -n iso;  with_iso=$OUT; mk -n test; with_test=$OUT
cp "$SB/Makefile" "$SB/Makefile.bak"; cp "$SB/make/aarch64.mk" "$SB/aarch64.mk.bak"
rm -f "$SB/make/aarch64.mk"; sed -i '/make\/aarch64.mk/d' "$SB/Makefile"
mk -n iso; without_iso=$OUT; mk -n test; without_test=$OUT
assert_eq "make -n iso identical with and without the aarch64 include" "$with_iso" "$without_iso"
assert_eq "make -n test identical with and without the aarch64 include" "$with_test" "$without_test"
cp "$SB/Makefile.bak" "$SB/Makefile"; cp "$SB/aarch64.mk.bak" "$SB/make/aarch64.mk"
# x86 goals never call the aarch64 runner
: > "$LOG"; mk iso; mk test; mk all; mk run; mk debug
assert_eq "iso/test/all/run/debug never call the aarch64 runner" 0 "$(a64)"
# default goal stays help
mk; assert_contains "default goal is still help" "$OUT" "Axiovarn build system"
mk help
assert_contains "make help lists aarch64" "$OUT" "  aarch64      "
assert_contains "make help lists test-aarch64" "$OUT" "  test-aarch64 "
# -j: both goals together, each runner call happens
: > "$LOG"; mk -j4 aarch64 test-aarch64 AARCH64_QEMU=true
assert_rc_zero "make -j4 aarch64 test-aarch64 exits 0" $RC
assert_eq "-j4: runner called twice" 2 "$(a64)"
# clean removes build/aarch64 (inside BUILD) and nothing else is needed
mkdir -p "$SB/build/aarch64"; : > "$SB/build/aarch64/kernel.img"; : > "$SB/build/.axiovarn-build"
mk clean; assert_rc_zero "make clean exits 0" $RC
[ ! -e "$SB/build/aarch64" ] && pass "make clean removes build/aarch64" || fail "build/aarch64 survived make clean"
# the file itself: no deleting recipe, only AARCH64_* / AX_* variables are defined
dels=$(grep -nE '(^|[^[:alnum:]_-])rm[[:space:]]|\$[({]RM[)}]|-delete|find ' "$AX_ROOT/make/aarch64.mk" | grep -vE '^[0-9]+:[[:space:]]*#')
[ -z "$dels" ] && pass "make/aarch64.mk has no rm/find recipe" || fail "make/aarch64.mk deletes something" "$dels"
vars=$(grep -oE '^[A-Za-z_][A-Za-z0-9_-]*[[:space:]]*[:?+]?=' "$AX_ROOT/make/aarch64.mk" | sed 's/[[:space:]]*[:?+]*=$//' | grep -vE '^(AARCH64_[A-Z]+|AX_ENV_[a-z0-9-]+)$')
[ -z "$vars" ] && pass "make/aarch64.mk defines only AARCH64_* and AX_ENV_* variables" || fail "make/aarch64.mk defines other variables" "$vars"
finish
