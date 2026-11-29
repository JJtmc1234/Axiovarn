#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# `make release` and `make release-check` (make/release.mk, T036). Owner: L02-W06. Uses lib.sh from L02-W07.
# All delegates are stubs. Run: AX_ROOT=<tree with Makefile+make/> bash tests/make/test_release_make.sh
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }

# The sandbox is a real git repo (the dirty check uses git); build output and logs are ignored.
printf '%s\n' 'build/' '/releases/' 'out/' '.config' '*.log' > "$SB/.gitignore"
gitq() { git -C "$SB" -c user.name=t -c user.email=t@example.invalid -c commit.gpgsign=false "$@"; }
chmod +x "$SB/scripts/mkiso.sh"

cat > "$SB/scripts/version.sh" <<'EOF'
#!/bin/sh
if [ "$1" = --string ]; then echo "${STUB_VERSION-0.0.1-dev.1}"; exit 0; fi
if [ "$1" = --epoch ]; then [ -n "$STUB_EPOCH" ] && echo "$STUB_EPOCH"; exit 0; fi
d="$BUILD/generated/ax"; mkdir -p "$d"
echo '#define AX_VERSION "stub"' > "$d/version.h.tmp"
if cmp -s "$d/version.h.tmp" "$d/version.h"; then rm -f "$d/version.h.tmp"; else mv "$d/version.h.tmp" "$d/version.h"; fi
EOF
cat > "$SB/scripts/mkiso.sh" <<'EOF'
#!/bin/sh
echo "mkiso AXV_CONFIG=$AXV_CONFIG ISO=$ISO BUILD=$BUILD BOOT_TIMEOUT=${BOOT_TIMEOUT-unset} SDE=${SOURCE_DATE_EPOCH-unset}" >> "$STUB_LOG"
[ -n "$STUB_RC_mkiso" ] && exit "$STUB_RC_mkiso"
mkdir -p "$(dirname "$ISO")" && echo iso > "$ISO"
EOF
cat > "$SB/scripts/release.sh" <<'EOF'
#!/bin/sh
echo "release AXV_OUT=$AXV_OUT AXV_BUILD=$AXV_BUILD AXV_CONFIG=$AXV_CONFIG AXV_KERNEL=$AXV_KERNEL AXV_TEST_JSON=$AXV_TEST_JSON JSONOK=$([ -s "$AXV_TEST_JSON" ] && echo yes || echo no) TEST_STATUS=${TEST_STATUS-unset} ALLOW_DIRTY=${ALLOW_DIRTY-unset} ALLOW_UNPUSHED=${ALLOW_UNPUSHED-unset} SDE=${SOURCE_DATE_EPOCH-unset} AXV_BUILD_ISO=$([ -f "$AXV_BUILD/axiovarn.iso" ] && echo yes || echo no)" >> "$STUB_LOG"
[ -n "$STUB_RC_release" ] && exit "$STUB_RC_release"
[ "$TEST_STATUS" = 0 ] || { echo "release.sh: tests failed; refusing" >&2; exit 1; }
v=$("$(dirname "$0")/version.sh" --string)${STUB_SUFFIX-}
d="$AXV_OUT/$v"; mkdir -p "$d" || exit 9
[ -n "$STUB_NOFILES" ] && { echo "$v"; exit 0; }
for f in "axiovarn-$v.iso" SHA256SUMS manifest.json RELEASE-NOTES.md; do echo x > "$d/$f"; done
echo "$v"
EOF
cat > "$SB/tests/boot/axv-test" <<'EOF'
#!/bin/sh
cd / || exit 90
echo "axv-test args=[$*] AXV_ISO=$AXV_ISO AXV_BUILD=$AXV_BUILD" >> "$STUB_LOG"
case " $* " in *" --json "*) echo '{"schema": 1}';; esac
exit "${STUB_RC_axv_test:-0}"
EOF
chmod +x "$SB/tests/boot/axv-test"
cat > "$SB/scripts/release-check.sh" <<'EOF'
#!/bin/sh
cd / || exit 90
echo "release-check ARGC=$# WORK=$1 SDE=${SOURCE_DATE_EPOCH-unset} KERNEL=${KERNEL-unset} ISO=${ISO-unset} BUILD=${BUILD-unset} AXV_BUILD=${AXV_BUILD-unset} AXV_ISO=${AXV_ISO-unset} MAKEFLAGS=${MAKEFLAGS-unset} DEFCONFIG=${DEFCONFIG-unset}" >> "$STUB_LOG"
[ $# -eq 1 ] && [ -d "$1" ] || exit 91
[ -z "$(ls -A "$1")" ] || exit 92
[ -n "$STUB_KEEPFILE" ] && : > "$1/$STUB_KEEPFILE"
exit "${STUB_RC_release_check:-0}"
EOF
chmod +x "$SB/scripts/version.sh" "$SB/scripts/mkiso.sh" "$SB/scripts/release.sh" "$SB/scripts/release-check.sh"
cp -r "$AX_ROOT/configs" "$SB/configs"
cat > "$SB/scripts/axconfig.py" <<'EOF'
import os, sys
a = sys.argv; cfg = a[a.index('--config') + 1]; src = a[-1]
lines = [l.rstrip('\n') for l in open(src) if l.strip() and not l.startswith('# ') or l.startswith('# CONFIG_')]
dbg = 'CONFIG_DEBUG=y' in lines
if not os.environ.get('STUB_NO_PH_DEFAULT'):       # the Kconfig default: PANIC_HARDENED=y when !DEBUG
    lines.append('# CONFIG_PANIC_HARDENED is not set' if dbg else 'CONFIG_PANIC_HARDENED=y')
os.makedirs(os.path.dirname(os.path.abspath(cfg)), exist_ok=True)
open(cfg, 'w').write('\n'.join(lines) + '\n')
EOF
cat > "$SB/scripts/genconfig.py" <<'EOF'
import os, re, sys
a = sys.argv
cfg = a[a.index('--config') + 1]; mk = a[a.index('--mk') + 1]; hdr = a[a.index('--header') + 1]
m, h = [], []
for l in open(cfg):
    l = l.strip()
    x = re.match(r'CONFIG_(\w+)=(.*)$', l); y = re.match(r'# CONFIG_(\w+) is not set$', l)
    if x:
        m.append('CONFIG_%s=%s' % x.groups()); h.append('#define CONFIG_%s %s' % (x.group(1), 1 if x.group(2) == 'y' else x.group(2)))
    elif y:
        m.append('CONFIG_%s=n' % y.group(1)); h.append('/* CONFIG_%s is not set */' % y.group(1))
for p, t in ((mk, m), (hdr, h)):
    os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, 'w').write('\n'.join(t) + '\n')
EOF
gitq init -q && gitq add -A && gitq commit -qm base
SDE=$(gitq log -1 --format=%ct)
R=$SB/releases
# Nothing in this test deletes a directory: trash() moves it into the private base $AX_TMP (outside the git sandbox),
# which lib.sh removes at exit. (Hygiene lint rule A: no recursive removal of a path this script did not mktemp.)
TN=0
trash() { local p; for p in "$@"; do if [ -e "$p" ] || [ -L "$p" ]; then TN=$((TN+1)); mv -- "$p" "$AX_TMP/trash.$TN"; fi; done; }
reset() { trash "$SB/build" "$SB/releases"; : > "$LOG"; }
mkrel() { mkdir -p "$R"; : > "$R/.axiovarn-releases"; }
lg() { grep "^$1 " "$LOG"; }

# ---- green release
reset; mk release
assert_rc_zero "release passes with green stubs" $RC
assert_eq "normal ISO built in build/release-work (one mkiso for it, one for the boot-test ISO)" "2" "$(calls mkiso)"
assert_contains "release ISO is under release-work.<random>" "$(lg mkiso)" "ISO=$SB/build/release-work."
assert_eq "release ISO build does not default BOOT_TIMEOUT" "1" "$(lg mkiso | grep -c 'ISO=.*release-work.* BOOT_TIMEOUT=unset')"
assert_eq "axv-test ran (full make test flow)" 1 "$(calls axv-test)"
assert_eq "release.sh ran once" 1 "$(calls release)"
order=$(grep -n -E '^(mkiso|axv-test|release) ' "$LOG" | sed 's/^[0-9]*:\([a-z-]*\) .*/\1/' | tr '\n' ' ')
assert_eq "order: ISO, boot-test ISO, tests, release" "mkiso mkiso axv-test release " "$order"
r=$(lg release)
assert_contains "AXV_OUT absolute" "$r" "AXV_OUT=$R "
assert_contains "AXV_BUILD = abs release-work (holds the normal ISO and kernel)" "$r" "AXV_BUILD=$SB/build/release-work."
assert_contains "release-work holds axiovarn.iso for release.sh" "$r" "AXV_BUILD_ISO=yes"
assert_contains "AXV_KERNEL absolute" "$r" "AXV_KERNEL=$SB/build/release-work."
assert_contains "AXV_CONFIG is the release config under release-work (not the user .config)" "$r" "AXV_CONFIG=$SB/build/release-work."
assert_not_contains "AXV_CONFIG is not .config" "$r" "AXV_CONFIG=$SB/.config "
assert_contains "AXV_TEST_JSON absolute under build" "$r" "AXV_TEST_JSON=$SB/build/release-work."
assert_contains "axv-test --json report is non-empty when release.sh runs" "$r" "JSONOK=yes"
assert_contains "TEST_STATUS=0 on green tests" "$r" "TEST_STATUS=0 "
assert_contains "axv-test run with --json" "$(lg axv-test)" "args=[--json]"
assert_contains "axv-test sees the boot-test ISO" "$(lg axv-test)" "AXV_ISO=$SB/build/test/axiovarn.iso"
assert_contains "SOURCE_DATE_EPOCH defaults to the HEAD commit time" "$r" "SDE=$SDE"
assert_contains "mkiso got the same SOURCE_DATE_EPOCH" "$(lg mkiso | head -1)" "SDE=$SDE"
assert_contains "ALLOW_DIRTY not passed when not set" "$r" "ALLOW_DIRTY=unset"
assert_contains "ALLOW_UNPUSHED not passed when not set" "$r" "ALLOW_UNPUSHED=unset"
assert_eq "latest-good is a RELATIVE symlink to the version" "0.0.1-dev.1" "$(readlink "$R/latest-good")"
assert_eq "release dir has the four files" "yes" "$([ -f "$R/0.0.1-dev.1/SHA256SUMS" ] && [ -f "$R/0.0.1-dev.1/manifest.json" ] && echo yes || echo no)"
assert_eq "build dir has the clean-guard marker" "yes" "$([ -f "$SB/build/.axiovarn-build" ] && echo yes || echo no)"
assert_not_contains "no leftover temp symlink" "$(ls -A "$R")" ".latest-good.new"
reset; mk_env STUB_VERSION=0.0.1-dev.2 -- release SOURCE_DATE_EPOCH=12345
assert_contains "user SOURCE_DATE_EPOCH wins" "$(lg release)" "SDE=12345"
assert_eq "second release moves latest-good" "0.0.1-dev.2" "$(readlink "$R/latest-good")"

# ---- version.sh --epoch is the source of SOURCE_DATE_EPOCH; a user value still wins; release-work is rebuilt clean
reset; mk_env STUB_EPOCH=4242 -- release
assert_contains "SOURCE_DATE_EPOCH comes from version.sh --epoch" "$(lg release)" "SDE=4242"
assert_contains "ISO build sees the same SOURCE_DATE_EPOCH" "$(lg mkiso | head -1)" "SDE=4242"
reset; mk_env STUB_EPOCH=4242 -- release SOURCE_DATE_EPOCH=99
assert_contains "user SOURCE_DATE_EPOCH beats version.sh --epoch" "$(lg release)" "SDE=99"
reset; mk release; w1=$(lg release | grep -o 'AXV_BUILD=[^ ]*')
echo stale > "${w1#AXV_BUILD=}/stale.o"; : > "$LOG"; trash "$R/0.0.1-dev.1"
mk release
assert_rc_zero "second release in the same build dir" $RC
w2=$(lg release | grep -o 'AXV_BUILD=[^ ]*')
assert_eq "each release builds in a FRESH work dir" "yes" "$([ -n "$w1" ] && [ -n "$w2" ] && [ "$w1" != "$w2" ] && echo yes || echo no)"
assert_eq "the old work dir is not deleted by make release (make clean removes it)" "yes" "$([ -e "${w1#AXV_BUILD=}/stale.o" ] && echo yes || echo no)"
assert_eq "the fresh work dir does not contain the old file" "no" "$([ -e "${w2#AXV_BUILD=}/stale.o" ] && echo yes || echo no)"
assert_eq "make release has no recursive removal in release.mk" "" "$(grep -nE 'rm[[:space:]]+-[A-Za-z]*[rR]|-delete|rmtree' "$AX_ROOT/make/release.mk" | grep -v '^[0-9]*:[[:space:]]*#')"

# ---- an existing version is never overwritten, and fails BEFORE anything is built
reset; mkrel; mkdir -p "$R/0.0.1-dev.1"; echo precious > "$R/0.0.1-dev.1/SHA256SUMS"; ln -s 0.0.1-dev.1 "$R/latest-good"
mk release
assert_rc_nonzero "existing version dir: fails" $RC
assert_contains "says why" "$OUT" "already exists"
assert_contains "names the rule" "$OUT" "never overwritten"
assert_eq "nothing built" 0 "$(calls mkiso)"
assert_eq "release.sh not run" 0 "$(calls release)"
assert_eq "existing release untouched" "precious" "$(cat "$R/0.0.1-dev.1/SHA256SUMS")"

# release.sh appends -unpushed: the early check must see that name too (no tests run before refusing)
reset; mkrel; mkdir -p "$R/0.0.1-dev.1-unpushed"
mk release ALLOW_UNPUSHED=1
assert_rc_nonzero "existing <version>-unpushed refused early" $RC
assert_contains "names the suffixed version" "$OUT" "release 0.0.1-dev.1-unpushed already exists"
assert_eq "suffixed duplicate: nothing built" 0 "$(calls mkiso)"
assert_eq "suffixed duplicate: no tests run" 0 "$(calls axv-test)"
reset; mkrel; mkdir -p "$R/0.0.1-dev.1-unpushed"; mk release
assert_rc_zero "-unpushed dir is not a clash without ALLOW_UNPUSHED" $RC

# ---- a failing test publishes NO release and keeps latest-good
reset; mkrel; mkdir -p "$R/0.0.0-old"; ln -s 0.0.0-old "$R/latest-good"
mk_env STUB_RC_axv_test=1 -- release
assert_rc_nonzero "failing tests fail make release" $RC
assert_contains "says no release was published" "$OUT" "NO release was published"
assert_eq "release.sh IS called after failing tests so the refusal is visible" 1 "$(calls release)"
assert_contains "release.sh got the failing TEST_STATUS" "$(lg release)" "TEST_STATUS=1 "
assert_contains "refusal visible in the output" "$OUT" "release.sh: tests failed; refusing"
assert_contains "release.sh refusal status named" "$OUT" "scripts/release.sh exited with status 1"
assert_eq "no release dir created" "no" "$([ -e "$R/0.0.1-dev.1" ] && echo yes || echo no)"
assert_eq "latest-good unchanged after failing tests" "0.0.0-old" "$(readlink "$R/latest-good")"
reset; mkrel; mkdir -p "$R/0.0.0-old"; ln -s 0.0.0-old "$R/latest-good"
mk_env STUB_RC_axv_test=33 -- release
assert_rc_nonzero "axv-test status 33 is not a pass for release either" $RC
assert_eq "latest-good unchanged (33)" "0.0.0-old" "$(readlink "$R/latest-good")"
assert_contains "33 reaches release.sh as TEST_STATUS=33" "$(lg release)" "TEST_STATUS=33 "
# a buggy release.sh that exits 0 although the tests failed must not move latest-good
reset; mkrel; mkdir -p "$R/0.0.0-old"; ln -s 0.0.0-old "$R/latest-good"
cp "$SB/scripts/release.sh" "$SB/scripts/release.sh.keep"
printf '#!/bin/sh\necho 0.0.1-dev.1\nexit 0\n' > "$SB/scripts/release.sh"
mk_env STUB_RC_axv_test=1 -- release
assert_rc_nonzero "release.sh exit 0 despite failed tests: make still refuses" $RC
assert_eq "latest-good unchanged (lying release.sh)" "0.0.0-old" "$(readlink "$R/latest-good")"
mv "$SB/scripts/release.sh.keep" "$SB/scripts/release.sh"; chmod +x "$SB/scripts/release.sh"
# version suffix added by release.sh (e.g. -unpushed): latest-good follows what release.sh printed
reset; mk_env STUB_SUFFIX=-unpushed -- release ALLOW_UNPUSHED=1
assert_rc_zero "suffixed version released" $RC
assert_eq "latest-good points at the version release.sh printed" "0.0.1-dev.1-unpushed" "$(readlink "$R/latest-good")"
# release ISO build failure
reset; mkrel; mkdir -p "$R/0.0.0-old"; ln -s 0.0.0-old "$R/latest-good"
mk_env STUB_RC_mkiso=3 -- release
assert_rc_nonzero "ISO build failure fails release" $RC
assert_contains "ISO failure names the step" "$OUT" "building the release ISO"
assert_eq "no tests after ISO failure" 0 "$(calls axv-test)"
assert_eq "latest-good unchanged (ISO failure)" "0.0.0-old" "$(readlink "$R/latest-good")"

# ---- release.sh failure, or success with missing output: latest-good does not move
reset; mkrel; mkdir -p "$R/0.0.0-old"; ln -s 0.0.0-old "$R/latest-good"
mk_env STUB_RC_release=5 -- release
assert_rc_nonzero "release.sh failure fails make release" $RC
assert_contains "real release.sh status reported" "$OUT" "scripts/release.sh exited with status 5"
assert_eq "latest-good unchanged after release.sh failure" "0.0.0-old" "$(readlink "$R/latest-good")"
reset; mkrel; mkdir -p "$R/0.0.0-old"; ln -s 0.0.0-old "$R/latest-good"
mk_env STUB_NOFILES=1 -- release
assert_rc_nonzero "release.sh exits 0 without writing the files: not a release" $RC
assert_contains "names the missing file" "$OUT" "is missing; latest-good NOT moved"
assert_eq "latest-good unchanged (missing files)" "0.0.0-old" "$(readlink "$R/latest-good")"

# ---- dirty tree
reset; echo junk > "$SB/untracked.txt"
mk release
assert_rc_nonzero "untracked file: dirty tree refused" $RC
assert_contains "dirty message names ALLOW_DIRTY" "$OUT" "ALLOW_DIRTY=1"
assert_contains "dirty message lists the file" "$OUT" "untracked.txt"
assert_eq "dirty: nothing built" 0 "$(calls mkiso)"
assert_eq "dirty: release.sh not run" 0 "$(calls release)"
reset; mk release ALLOW_DIRTY=1
assert_rc_zero "ALLOW_DIRTY=1 allows a dirty tree" $RC
assert_contains "ALLOW_DIRTY passed on to release.sh" "$(lg release)" "ALLOW_DIRTY=1"
reset; rm -f "$SB/untracked.txt"; echo change >> "$SB/keep_source.c"
mk release
assert_rc_nonzero "modified tracked file: dirty tree refused" $RC
gitq checkout -q -- keep_source.c
reset; mkdir -p "$SB/agents/X"; echo s > "$SB/agents/X/STATE.md"; echo c > "$SB/.config.old"
mk release
assert_rc_zero "agents/ and .config.old do not count as dirty (like version.sh)" $RC
reset; mk release ALLOW_DIRTY=0
assert_rc_zero "ALLOW_DIRTY=0 on a clean tree is fine" $RC
reset; echo junk > "$SB/untracked.txt"; mk release ALLOW_DIRTY=0
assert_rc_nonzero "ALLOW_DIRTY=0 does not override" $RC
rm -f "$SB/untracked.txt"

# ---- unpushed HEAD: release.sh decides; make only passes ALLOW_UNPUSHED through, never sets it
reset; mk release ALLOW_UNPUSHED=1
assert_contains "ALLOW_UNPUSHED passed through when the user sets it" "$(lg release)" "ALLOW_UNPUSHED=1"
reset; mk_env STUB_RC_release=4 -- release
assert_not_contains "ALLOW_UNPUSHED not invented by make" "$(lg release)" "ALLOW_UNPUSHED=1"
assert_eq "release.mk never runs git fetch/push/pull/remote" "" "$(grep -nE 'git[^#]*(fetch|push|pull|remote|clone)' "$AX_ROOT/make/release.mk" | grep -v '^[0-9]*:#')"

# ---- missing delegates: clear message, nothing built, never a pass
reset; mv "$SB/scripts/release.sh" "$SB/scripts/release.sh.off"; mk release
assert_rc_nonzero "missing release.sh fails" $RC
assert_contains "missing release.sh: not yet available (owner L02)" "$OUT" "not yet available: scripts/release.sh does not exist (owner L02)"
assert_eq "missing release.sh: nothing built" 0 "$(calls mkiso)"
mv "$SB/scripts/release.sh.off" "$SB/scripts/release.sh"
reset; mv "$SB/tests/boot/axv-test" "$SB/tests/boot/axv-test.off"; mk release
assert_rc_nonzero "no axv-test: release refused (a smoke-only run is not a release test)" $RC
assert_contains "no axv-test: owner named" "$OUT" "not yet available: tests/boot/axv-test does not exist (owner L08)"
assert_eq "no axv-test: nothing built" 0 "$(calls mkiso)"
mv "$SB/tests/boot/axv-test.off" "$SB/tests/boot/axv-test"
reset; chmod -x "$SB/scripts/release.sh"; mk release
assert_rc_nonzero "non-executable release.sh fails" $RC
assert_contains "non-executable message" "$OUT" "scripts/release.sh is not executable"
chmod +x "$SB/scripts/release.sh"
reset; mk_env STUB_VERSION= -- release
assert_rc_nonzero "empty version string fails" $RC
assert_eq "empty version: nothing built" 0 "$(calls mkiso)"
reset; mk_env 'STUB_VERSION=../evil' -- release
assert_rc_nonzero "unusable version string refused" $RC
reset; mk release SOURCE_DATE_EPOCH=abc
assert_rc_nonzero "non-numeric SOURCE_DATE_EPOCH refused" $RC
assert_eq "bad SDE: nothing built" 0 "$(calls mkiso)"

# ---- make -n changes nothing and runs no stub
reset; mk -n release
assert_rc_zero "make -n release succeeds" $RC
assert_eq "make -n: no mkiso" 0 "$(calls mkiso)"
assert_eq "make -n: no axv-test" 0 "$(calls axv-test)"
assert_eq "make -n: no release.sh" 0 "$(calls release)"
assert_eq "make -n: no build/release created" "no" "$([ -e "$R" ] && echo yes || echo no)"
reset; mk -n release-check
assert_eq "make -n release-check: stub not run" 0 "$(calls release-check)"
assert_eq "make -n release-check: no dirs" "no" "$([ -e "$SB/build/release-check" ] && echo yes || echo no)"

# ---- V=1 and -j
reset; mk release V=1 -j4
assert_rc_zero "release works with V=1 -j4" $RC
reset; mk -j4 release
assert_rc_zero "release works with -j4" $RC
assert_eq "-j4: order unchanged (release last)" "release" "$(grep -E '^(mkiso|axv-test|release) ' "$LOG" | tail -1 | cut -d' ' -f1)"

# ---- BUILD override: release dirs live inside BUILD
reset; trash "$SB/out"; mk release BUILD=out
assert_rc_zero "release with BUILD=out" $RC
assert_eq "BUILD=out: latest-good under releases" "0.0.1-dev.1" "$(readlink "$SB/releases/latest-good")"
assert_eq "BUILD=out: marker written" "yes" "$([ -f "$SB/out/.axiovarn-build" ] && echo yes || echo no)"
reset; mk release BUILD=out >/dev/null; mk clean BUILD=out
assert_rc_zero "make clean removes the release dirs with BUILD (guard accepts them)" $RC
assert_eq "clean removed out/" "no" "$([ -e "$SB/out" ] && echo yes || echo no)"

# ---- releases live OUTSIDE BUILD: clean and distclean never touch them
reset; mk release
assert_rc_zero "release for the clean test" $RC
assert_eq "marker .axiovarn-releases created" "yes" "$([ -f "$R/.axiovarn-releases" ] && echo yes || echo no)"
mk clean
assert_rc_zero "make clean after a release" $RC
assert_eq "clean removed build/" "no" "$([ -e "$SB/build" ] && echo yes || echo no)"
assert_eq "clean kept the release" "0.0.1-dev.1" "$(readlink "$R/latest-good")"
assert_eq "clean kept the release files" "yes" "$([ -f "$R/0.0.1-dev.1/SHA256SUMS" ] && echo yes || echo no)"
mk distclean
assert_eq "distclean kept the release" "0.0.1-dev.1" "$(readlink "$R/latest-good")"
echo 'CONFIG_STUB=y' > "$SB/.config"
assert_eq "the real .gitignore ignores /releases/" "/releases/" "$(grep -x '/releases/' "$AX_ROOT/.gitignore")"
# a second release does not see the first one as dirt (releases/ is ignored)
reset; mk release; mk_env STUB_VERSION=0.0.1-dev.9 -- release
assert_rc_zero "second release: first one is not dirt" $RC
assert_eq "latest-good moved to the second release" "0.0.1-dev.9" "$(readlink "$R/latest-good")"
assert_eq "first release still there" "yes" "$([ -f "$R/0.0.1-dev.1/SHA256SUMS" ] && echo yes || echo no)"

# ---- RELEASE_DIR override and guard
reset; mk release RELEASE_DIR=outrel
assert_rc_zero "RELEASE_DIR=outrel (relative) works" $RC
assert_contains "release.sh got the absolute override" "$(lg release)" "AXV_OUT=$SB/outrel "
assert_eq "marker in the override" "yes" "$([ -f "$SB/outrel/.axiovarn-releases" ] && echo yes || echo no)"
trash "$SB/outrel"
mkdir -p "$SB/abs-rel"; ARD=$SB/abs-rel; reset; mk release RELEASE_DIR="$ARD"
assert_rc_zero "RELEASE_DIR absolute and empty existing dir works" $RC
assert_eq "absolute RELEASE_DIR: latest-good there" "0.0.1-dev.1" "$(readlink "$ARD/latest-good")"
reset; mkdir -p "$SB/full"; echo x > "$SB/full/file"; mk release RELEASE_DIR=full
assert_rc_nonzero "non-empty dir without marker refused" $RC
assert_contains "marker rule named" "$OUT" ".axiovarn-releases marker"
assert_eq "refused dir untouched (no marker added)" "no" "$([ -e "$SB/full/.axiovarn-releases" ] && echo yes || echo no)"
assert_eq "refused: nothing built" 0 "$(calls mkiso)"
for bad in "" . .. / ./ build build/sub "$SB/build" "$SB" "$HOME" .git .git/x .worktrees "a b" "a'b" 'a;b' '$(x)'; do
  reset; mk release RELEASE_DIR="$bad"
  assert_rc_nonzero "RELEASE_DIR='$bad' refused" $RC
  assert_contains "RELEASE_DIR='$bad' refusal message" "$OUT" "refusing RELEASE_DIR"
  assert_eq "RELEASE_DIR='$bad': nothing built" 0 "$(calls mkiso)"
done
reset; mk release BUILD=out RELEASE_DIR=out
assert_rc_nonzero "RELEASE_DIR equal to BUILD refused" $RC
reset; ln -s "$SB/build" "$SB/linkrel"; mk release RELEASE_DIR=linkrel
assert_rc_nonzero "RELEASE_DIR that is a symlink refused" $RC
rm -f "$SB/linkrel"
reset; mk release CASE=kernel-smp
assert_rc_nonzero "CASE refused for a release" $RC
assert_contains "CASE message" "$OUT" "CASE is not supported for a release"
assert_eq "CASE refused: nothing built" 0 "$(calls mkiso)"
reset; mk -n release RELEASE_DIR=newrel
assert_eq "make -n creates no release dir" "no" "$([ -e "$SB/newrel" ] && echo yes || echo no)"

# ---- release-check
reset; mk release-check
assert_rc_zero "release-check passes when the script exits 0" $RC
c=$(lg release-check)
assert_contains "release-check gets exactly one argument" "$c" "ARGC=1 "
assert_contains "release-check WORKDIR absolute, private, under build/release-check" "$c" "WORK=$SB/build/release-check/run."
assert_contains "release-check env: KERNEL/ISO/BUILD/AXV_* removed (they would override the two BUILD= dirs)" "$c" "KERNEL=unset ISO=unset BUILD=unset AXV_BUILD=unset AXV_ISO=unset MAKEFLAGS=unset"
assert_contains "release-check SOURCE_DATE_EPOCH = HEAD commit time" "$c" "SDE=$SDE"
assert_eq "work dir is private (one run.* dir) and kept; make clean removes it with BUILD" "1" "$(ls "$SB/build/release-check" | grep -c "^run\.")"
reset; mk_env STUB_RC_release_check=1 STUB_KEEPFILE=report -- release-check
assert_contains "work dir kept when the builds differ" "$OUT" "work dir kept: $SB/build/release-check/run."
assert_eq "kept work dir holds the script output" "yes" "$(ls "$SB"/build/release-check/run.*/report >/dev/null 2>&1 && echo yes || echo no)"
reset; mk BUILD=out KERNEL=out/k ISO=out/i release-check
assert_contains "command-line KERNEL/ISO/BUILD do not leak to the script" "$(lg release-check)" "KERNEL=unset ISO=unset BUILD=unset"
assert_contains "BUILD=out: work dir under out/release-check" "$(lg release-check)" "WORK=$SB/out/release-check/run."
reset; mk release-check
assert_eq "release-check marker" "yes" "$([ -f "$SB/build/.axiovarn-build" ] && echo yes || echo no)"
reset; mk release-check SOURCE_DATE_EPOCH=777
assert_contains "release-check honours SOURCE_DATE_EPOCH" "$(lg release-check)" "SDE=777"
reset; mk_env STUB_RC_release_check=1 -- release-check
assert_rc_nonzero "different builds fail release-check" $RC
assert_contains "release-check reports the script status" "$OUT" "scripts/release-check.sh exited with status 1"
reset; mv "$SB/scripts/release-check.sh" "$SB/scripts/release-check.sh.off"; mk release-check
assert_rc_nonzero "missing release-check.sh fails" $RC
assert_contains "missing release-check.sh message" "$OUT" "not yet available: scripts/release-check.sh does not exist (owner L02)"
mv "$SB/scripts/release-check.sh.off" "$SB/scripts/release-check.sh"

# ---- release profile: DEBUG off, PANIC_HARDENED on (L02 decision), checked on the generated config of the release work dir
trash "$SB/abs-rel" "$SB/full"   # left over by the RELEASE_DIR tests above: they would make the sandbox dirty
rcfg() { ls -d "$SB"/build/release-work.*/config.mk 2>/dev/null | head -1; }
reset; mk release
assert_rc_zero "release with the default profile passes" $RC
assert_eq "default profile configs/release_defconfig exists and is non-debug" "yes" "$(grep -q '^# CONFIG_DEBUG is not set' "$SB/configs/release_defconfig" && ! grep -q '^CONFIG_DEBUG=y' "$SB/configs/release_defconfig" && echo yes || echo no)"
mkf=$(rcfg)
assert_eq "release config.mk: CONFIG_DEBUG=n" "CONFIG_DEBUG=n" "$(grep '^CONFIG_DEBUG=' "$mkf")"
assert_eq "release config.mk: CONFIG_PANIC_HARDENED=y" "CONFIG_PANIC_HARDENED=y" "$(grep '^CONFIG_PANIC_HARDENED=' "$mkf")"
ach=$(dirname "$mkf")/generated/ax/autoconf.h
assert_eq "release autoconf.h: PANIC_HARDENED defined" "1" "$(grep -c '^#define CONFIG_PANIC_HARDENED 1' "$ach")"
assert_eq "release autoconf.h: DEBUG not defined" "0" "$(grep -c '^#define CONFIG_DEBUG ' "$ach")"
assert_contains "make prints the two values" "$OUT" "release profile release: CONFIG_DEBUG=n CONFIG_PANIC_HARDENED=y"
assert_eq "user .config is untouched by make release" "CONFIG_STUB=y" "$(cat "$SB/.config")"
assert_eq "release ISO and boot-test ISO are both built from the release config" "2" "$(lg mkiso | grep -c "AXV_CONFIG=$SB/build/release-work\.[A-Za-z0-9]*/config ")"

# negative cases: a DEBUG=y profile, and a Kconfig where PANIC_HARDENED does not come on, must NOT release
reset; mk release RELEASE_DEFCONFIG=x86_64
assert_rc_nonzero "RELEASE_DEFCONFIG=x86_64 (DEBUG=y) is refused" $RC
assert_contains "refusal names DEBUG=y and PANIC_HARDENED" "$OUT" "gives DEBUG=y PANIC_HARDENED=n"
assert_eq "refused before any ISO is built" 0 "$(calls mkiso)"
assert_eq "refused before tests and release.sh" 0 "$(( $(calls axv-test) + $(calls release) ))"
assert_eq "nothing published on a DEBUG=y release" "no" "$([ -e "$R/latest-good" ] && echo yes || echo no)"
reset; mk release RELEASE_DEFCONFIG=qemu_defconfig
assert_rc_nonzero "RELEASE_DEFCONFIG=qemu_defconfig (name with suffix) is refused as DEBUG=y" $RC
reset; mk_env STUB_NO_PH_DEFAULT=1 -- release
assert_rc_nonzero "non-debug profile without PANIC_HARDENED=y is refused" $RC
assert_contains "refusal says PANIC_HARDENED is missing" "$OUT" "PANIC_HARDENED=unset"
assert_eq "no ISO built when PANIC_HARDENED is off" 0 "$(calls mkiso)"
# a DEBUG profile that sets PANIC_HARDENED=y by hand is still refused (DEBUG must be off)
printf '%s\n' 'CONFIG_ARCH_X86_64=y' 'CONFIG_DEBUG=y' 'CONFIG_PANIC_HARDENED=y' > "$SB/configs/dbgph_defconfig"
gitq add -A && gitq commit -qm profiles
reset; mk release RELEASE_DEFCONFIG=dbgph
assert_rc_nonzero "DEBUG=y with PANIC_HARDENED=y is still refused" $RC
assert_contains "refusal shows DEBUG=y" "$OUT" "DEBUG=y PANIC_HARDENED=y"
# override: another non-debug profile works; it is validated like the other variables
printf '%s\n' 'CONFIG_ARCH_X86_64=y' > "$SB/configs/other_defconfig"
gitq add -A && gitq commit -qm profile2
reset; mk release RELEASE_DEFCONFIG=other
assert_rc_zero "RELEASE_DEFCONFIG=other (non-debug) releases" $RC
assert_contains "profile name is shown" "$OUT" "release profile other:"
reset; mk release RELEASE_DEFCONFIG=other_defconfig
assert_rc_zero "RELEASE_DEFCONFIG accepts the _defconfig suffix" $RC
for bad in nosuch '../x' 'a b' '-x' "a'b" 'a;b' '/etc/passwd'; do
  reset; mk release "RELEASE_DEFCONFIG=$bad"
  assert_rc_nonzero "RELEASE_DEFCONFIG='$bad' is refused" $RC
  assert_eq "RELEASE_DEFCONFIG='$bad': nothing built" 0 "$(calls mkiso)"
done
reset; mk release RELEASE_DEFCONFIG=
assert_rc_nonzero "empty RELEASE_DEFCONFIG is refused" $RC
reset; mk release-check RELEASE_DEFCONFIG=x86_64
assert_rc_zero "release-check passes the (any) profile through: DEFCONFIG=x86_64_defconfig" $RC
reset; mk release-check
assert_contains "release-check uses the release profile (DEFCONFIG=release_defconfig, not the script default)" "$(lg release-check)" "DEFCONFIG=release_defconfig"
reset; mk release-check RELEASE_DEFCONFIG=nosuch
assert_rc_nonzero "release-check refuses an unknown profile" $RC
assert_eq "release-check did not run" 0 "$(calls release-check)"
reset; mk -n release
assert_eq "make -n release: still no config written" "no" "$(ls -d "$SB"/build/release-work.*/config 2>/dev/null | head -1 | grep -q . && echo yes || echo no)"

finish
