#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# (a) optional userspace/Makefile.inc  (b) ISO input staleness (boot/limine.conf, scripts/mkiso.sh, LIMINE_DIR).
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }
# ---- (a) no userspace include ----
mk help; assert_rc_zero "make help works without userspace/Makefile.inc" $RC
for w in userspace musl rootfs; do assert_not_contains "help has no '$w' line without the include" "$OUT" "$w"; done
mk; assert_rc_zero "plain make works" $RC; assert_contains "default goal is help" "$OUT" "Axiovarn build system"
# ---- with a stub include (its first rule must not hijack the default goal) ----
mkdir -p "$SB/userspace"
printf '%s\n' '.PHONY: userspace musl rootfs' 'userspace: musl rootfs' '	@echo built-userspace' 'musl:' '	@echo built-musl' 'rootfs:' '	@echo built-rootfs' > "$SB/userspace/Makefile.inc"
mk; assert_contains "default goal still help with userspace include" "$OUT" "Axiovarn build system"
mk help
for w in userspace musl rootfs; do assert_contains "help lists $w with the include" "$OUT" "$w"; done
mk -n userspace; assert_rc_zero "make -n userspace works" $RC; assert_contains "make -n userspace shows its recipe" "$OUT" "built-userspace"
mk userspace; assert_rc_zero "make userspace works" $RC
mkdir -p "$SB/build"; echo x > "$SB/build/f"; mk -n clean
assert_not_contains "make -n clean mentions no userspace path" "$OUT" "userspace"
mk clean; assert_rc_zero "make clean with userspace include" $RC
[ ! -e "$SB/build" ] && [ -f "$SB/userspace/Makefile.inc" ] && pass "clean removed only build/" || fail "clean touched userspace/ or left build/"
# ---- (b) ISO inputs ----
mkdir -p "$SB/boot"; echo conf > "$SB/boot/limine.conf"
old() { touch -d '10 minutes ago' "$@"; }
old "$SB/boot/limine.conf" "$SB/scripts/mkiso.sh" "$SB/Makefile" "$SB/.config"
: > "$LOG"; mk_env STUB_MAKE_ISO=1 -- iso
assert_rc_zero "first make iso" $RC; assert_eq "first build ran mkiso once" 1 "$(calls mkiso)"
[ -f "$SB/build/axiovarn.iso" ] && pass "stub iso exists" || fail "stub iso missing"
: > "$LOG"; mk_env STUB_MAKE_ISO=1 -- iso; assert_eq "second make iso is a no-op" 0 "$(calls mkiso)"
touch "$SB/boot/limine.conf"
: > "$LOG"; mk_env STUB_MAKE_ISO=1 -- iso; assert_eq "touching boot/limine.conf rebuilds the iso" 1 "$(calls mkiso)"
: > "$LOG"; mk_env STUB_MAKE_ISO=1 -- iso; assert_eq "then no-op again" 0 "$(calls mkiso)"
touch "$SB/scripts/mkiso.sh"
: > "$LOG"; mk_env STUB_MAKE_ISO=1 -- iso; assert_eq "touching scripts/mkiso.sh rebuilds the iso" 1 "$(calls mkiso)"
# LIMINE_DIR with files: touching one of them rebuilds
mkdir -p "$SB/lim"; for f in limine-bios-cd.bin limine-uefi-cd.bin limine-bios.sys BOOTX64.EFI; do echo x > "$SB/lim/$f"; old "$SB/lim/$f"; done
: > "$LOG"; mk_env STUB_MAKE_ISO=1 -- iso LIMINE_DIR="$SB/lim"; assert_rc_zero "make iso LIMINE_DIR=<dir with files>" $RC
: > "$LOG"; mk_env STUB_MAKE_ISO=1 -- iso LIMINE_DIR="$SB/lim"; assert_eq "no-op with LIMINE_DIR files unchanged" 0 "$(calls mkiso)"
touch "$SB/lim/limine-bios.sys"
: > "$LOG"; mk_env STUB_MAKE_ISO=1 -- iso LIMINE_DIR="$SB/lim"; assert_eq "touching a Limine file rebuilds the iso" 1 "$(calls mkiso)"
# missing Limine files and missing limine.conf must not break make
rm -f "$SB/build/axiovarn.iso"; mkdir -p "$SB/empty"; : > "$LOG"; mk iso LIMINE_DIR="$SB/empty"
assert_rc_zero "make iso with LIMINE_DIR=<empty dir> still runs" $RC; assert_eq "mkiso still called" 1 "$(calls mkiso)"
rm -f "$SB/build/axiovarn.iso" "$SB/boot/limine.conf"; : > "$LOG"; mk iso LIMINE_DIR="$SB/nonexistent"
assert_rc_zero "make iso with missing limine.conf and LIMINE_DIR still runs" $RC
mk -n iso LIMINE_DIR="$SB/nonexistent"; assert_rc_zero "make -n iso with missing Limine files" $RC
# exported to delegates
rm -f "$SB/build/axiovarn.iso"; : > "$LOG"; mk iso; l=$(grep '^mkiso ' "$LOG")
assert_contains "default LIMINE_CONF exported" "$l" "LIMINE_CONF=boot/limine.conf"
assert_contains "default LIMINE_DIR exported" "$l" "LIMINE_DIR=/usr/share/limine"
rm -f "$SB/build/axiovarn.iso"; : > "$LOG"; mk iso LIMINE_DIR=/x/y LIMINE_CONF=my.conf; l=$(grep '^mkiso ' "$LOG")
assert_contains "LIMINE_DIR override exported" "$l" "LIMINE_DIR=/x/y"
assert_contains "LIMINE_CONF override exported" "$l" "LIMINE_CONF=my.conf"
rm -f "$SB/build/axiovarn.iso"; : > "$LOG"; mk test LIMINE_DIR=/x/y; assert_contains "LIMINE_DIR reaches axv-test too" "$(grep '^axv-test ' "$LOG")" "LIMINE_DIR=/x/y"
finish
