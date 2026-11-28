#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# T036 part D: `make all` is the one command from a clean tree; config-needing goals without .config fail with the fix.
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
snap() { (cd "$SB" && find . -path ./stub.log -prune -o -print | LC_ALL=C sort | xargs -d '\n' stat -c '%n %s %Y' 2>/dev/null); }
# axconfig stub: like the real one it writes $CONFIG from the defconfig file given (here: copies it), and logs.
mkdir -p "$SB/configs"; echo 'CONFIG_FROM_DEFCONFIG=y' > "$SB/configs/x86_64_defconfig"
cat > "$SB/scripts/axconfig.py" <<'PY'
import sys, shutil
a = sys.argv; c = a[a.index('--config') + 1]
shutil.copy(a[-1], c)
PY
rm -f "$SB/.config"

# 1. each config-needing goal: rc 2, the exact fix, nothing created
for g in iso run debug test test-iso build/kernel.elf; do
  before=$(snap); mk $g
  assert_eq "make $g without .config exits 2" 2 "$RC"
  assert_contains "make $g names the fix" "$OUT" 'no .config: run `make all` or `make qemu_defconfig`'
  assert_eq "make $g created nothing" "$before" "$(snap)"
  assert_eq "make $g ran no delegate" 0 "$(wc -l < "$LOG")"
done
# the defconfig step may be combined with them in one command
mk qemu_defconfig iso 2>&1; assert_not_contains "make <profile>_defconfig iso is not refused" "$OUT" 'no .config: run'
rm -f "$SB/.config" "$SB/build" -r; : > "$LOG"

# 2. make all without .config: one line, config from the arch defconfig, ISO built
mk all
assert_rc_zero "make all without .config exits 0" $RC
assert_contains "make all says what it does" "$OUT" 'make all: no .config, using configs/x86_64_defconfig; run `make menuconfig` to change it'
assert_eq ".config came from configs/x86_64_defconfig" 'CONFIG_FROM_DEFCONFIG=y' "$(cat "$SB/.config")"
assert_eq "make all built the ISO (mkiso called once)" 1 "$(calls mkiso)"
[ -f "$SB/build/kernel.elf" ] && pass "make all built the kernel" || fail "make all built no kernel"
assert_contains "the new config was used by the build" "$(cat "$SB/build/generated/ax/autoconf.h")" 'CONFIG_STUB'

# 3. make all with an existing .config never overwrites it, and does not print the no-config line
echo 'CONFIG_MINE=y' > "$SB/.config"; : > "$LOG"
mk all
assert_rc_zero "make all with .config exits 0" $RC
assert_eq "existing .config untouched" 'CONFIG_MINE=y' "$(cat "$SB/.config")"
assert_not_contains "no 'no .config' line when .config exists" "$OUT" 'no .config'
mk -n all; assert_rc_zero "make -n all exits 0" $RC
mk help; assert_contains "help documents all" "$OUT" 'docs/BUILDING.md'
mk; assert_contains "bare make is still help" "$OUT" 'Axiovarn build system'
finish
