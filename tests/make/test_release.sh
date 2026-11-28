#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# scripts/release.sh: output layout, refusals, determinism, leak check. Fake ISO/kernel/test JSON,
# a private sandbox git repo, no network, no QEMU. Scratch space comes from lib.sh (~/.cache/axiovarn).
. "$(dirname "$0")/lib.sh"
ax_mktemp_into SBX release || exit 1
G() { git -C "$SBX/repo" -c user.name=t -c user.email=t@example.invalid "$@"; }
mkdir -p "$SBX/repo/scripts" "$SBX/repo/docs" "$SBX/bin" "$SBX/build" "$SBX/out"
for f in release.sh release-manifest.py version.sh; do cp "$AX_ROOT/scripts/$f" "$SBX/repo/scripts/"; done
cp "$AX_ROOT/docs/KNOWN-LIMITATIONS.md" "$SBX/repo/docs/"
G init -q "$SBX/repo"; G -C "$SBX/repo" checkout -q -b main 2>/dev/null
printf 'fake iso bytes\n' > "$SBX/build/axiovarn.iso"; printf 'fake kernel bytes\n' > "$SBX/build/kernel.elf"
printf '# comment\nCONFIG_A=y\nCONFIG_LOG_LEVEL=3\n# CONFIG_B is not set\nCONFIG_NAME="note home %s"\n' "/home/zz-fake-user/x" > "$SBX/dotconfig"
printf '# gen\nCONFIG_A=y\nCONFIG_LOG_LEVEL=3\nCONFIG_NAME="note home /home/zz-fake-user/x"\n' > "$SBX/build/config.mk"
cat > "$SBX/good.json" <<'J'
{"schema": 1, "ok": true, "run_base": "/home/zz-fake-user/.cache/runs", "summary": {"total": 2, "pass": 2},
 "cases": [{"name": "kernel-smp", "outcome": "pass", "reason": "ok at /home/zz-fake-user/run/serial.log on zz-fake-host", "exit_code": 0, "duration_s": 3.5, "run_dir": "/home/zz-fake-user/r1", "note": null},
           {"name": "boot-smoke", "outcome": "pass", "reason": "banner seen", "exit_code": 0, "duration_s": 2.0, "run_dir": "/home/zz-fake-user/r2", "note": null}]}
J
sed 's/"outcome": "pass", "reason": "banner seen"/"outcome": "fail", "reason": "no banner"/' "$SBX/good.json" > "$SBX/bad.json"
for t in clang ld.lld xorriso limine make; do printf '#!/bin/sh\necho "fake-%s 1.2.3 built on zz-fake-host in /home/zz-fake-user"\n' "$t" > "$SBX/bin/$t"; chmod +x "$SBX/bin/$t"; done
printf '#!/bin/sh\necho zz-fake-host\n' > "$SBX/bin/hostname"; chmod +x "$SBX/bin/hostname"
printf 'x\n' > "$SBX/repo/README"; G -C "$SBX/repo" add -A; G -C "$SBX/repo" commit -qm "first commit /home/zz-fake-user/leak"
G -C "$SBX/repo" remote add origin https://example.invalid/secret-org/secret-repo.git
push() { G -C "$SBX/repo" update-ref refs/remotes/origin/main HEAD; }; push
# the repo is clean only if build output etc. live outside it (they do), but scripts/__pycache__ must not appear
export PYTHONDONTWRITEBYTECODE=1

rel() { # [VAR=VAL ...] : run release.sh with a complete valid environment, sets OUT_TXT and RC
  OUT_TXT=$(env -i PATH="$SBX/bin:$PATH" HOME=/home/zz-fake-user SOURCE_DATE_EPOCH=1700000000 \
    AXV_BUILD="$SBX/build" AXV_CONFIG="$SBX/dotconfig" AXV_OUT="${OUTD:-$SBX/out}" AXV_TEST_JSON="$SBX/good.json" TEST_STATUS=0 \
    "$@" sh "$SBX/repo/scripts/release.sh" 2>&1); RC=$?
}
jq_() { python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); print(eval(sys.argv[2]))' "$1" "$2"; }
nrel() { find "${OUTD:-$SBX/out}" -mindepth 1 -maxdepth 1 | wc -l; }

# 1 success
rel; assert_rc_zero "release succeeds" $RC
V=$(printf '%s\n' "$OUT_TXT" | tail -1); D=$SBX/out/$V
case $V in 0.0.1-dev.1+g*) pass "version has the 0.0.1-dev.N+g<sha> form ($V)";; *) fail "version form" "$V";; esac
for f in "axiovarn-$V.iso" SHA256SUMS manifest.json RELEASE-NOTES.md; do [ -f "$D/$f" ] && pass "has $f" || fail "has $f"; done
assert_eq "no staging dir left" 1 "$(nrel)"
( cd "$D" && sha256sum -c SHA256SUMS >/dev/null 2>&1 ); assert_rc_zero "sha256sum -c SHA256SUMS passes" $?
cmp -s "$D/axiovarn-$V.iso" "$SBX/build/axiovarn.iso" && pass "ISO copy identical" || fail "ISO copy identical"
assert_eq "manifest parses; version" "$V" "$(jq_ "$D/manifest.json" "d['version']")"
assert_eq "manifest commit is full hash" "$(G -C "$SBX/repo" rev-parse HEAD)" "$(jq_ "$D/manifest.json" "d['git']['commit']")"
assert_eq "manifest dirty false" False "$(jq_ "$D/manifest.json" "d['git']['dirty']")"
assert_eq "manifest reproducible_from_origin true" True "$(jq_ "$D/manifest.json" "d['reproducible_from_origin']")"
assert_eq "manifest iso sha256" "$(sha256sum < "$SBX/build/axiovarn.iso" | cut -d' ' -f1)" "$(jq_ "$D/manifest.json" "d['artifacts']['iso']['sha256']")"
assert_eq "manifest kernel sha256" "$(sha256sum < "$SBX/build/kernel.elf" | cut -d' ' -f1)" "$(jq_ "$D/manifest.json" "d['artifacts']['kernel']['sha256']")"
assert_eq "manifest iso size" "$(stat -c %s "$SBX/build/axiovarn.iso")" "$(jq_ "$D/manifest.json" "d['artifacts']['iso']['size']")"
assert_eq "test counts" "2 2 0" "$(jq_ "$D/manifest.json" "'%d %d %d' % (d['tests']['counts']['total'], d['tests']['counts']['pass'], d['tests']['counts']['fail'])")"
assert_eq "cases sorted by name" "boot-smoke kernel-smp" "$(jq_ "$D/manifest.json" "' '.join(c['name'] for c in d['tests']['cases'])")"
assert_eq "config options embedded (config.mk)" "A LOG_LEVEL NAME" "$(jq_ "$D/manifest.json" "' '.join(d['config']['options'])")"
assert_eq "config source" config.mk "$(jq_ "$D/manifest.json" "d['config']['source']")"
assert_eq "config hash matches version.sh" "$(env AX_CONFIG_MK="$SBX/build/config.mk" "$SBX/repo/scripts/version.sh" --print | sed -n 's/^AX_CONFIG_HASH=//p')" "$(jq_ "$D/manifest.json" "d['config']['sha256']")"
assert_eq "known_limitations from docs" "$(grep -c '^- ' "$SBX/repo/docs/KNOWN-LIMITATIONS.md")" "$(jq_ "$D/manifest.json" "len(d['known_limitations'])")"
assert_eq "tool versions recorded" "5" "$(jq_ "$D/manifest.json" "len([v for v in d['tools'].values() if v and v.startswith('fake-')])")"
assert_contains "notes list the test table" "$(cat "$D/RELEASE-NOTES.md")" "| kernel-smp | pass |"
assert_contains "notes list known limitations" "$(cat "$D/RELEASE-NOTES.md")" "no testing on real hardware"
assert_contains "notes show the commit subject" "$(cat "$D/RELEASE-NOTES.md")" "first commit"
assert_eq "repo tree untouched" "" "$(G -C "$SBX/repo" status --porcelain --ignored)"

# 2 determinism: same inputs, different output dir, byte-identical manifest and notes
OUTD=$SBX/out2; mkdir -p "$OUTD"; rel; assert_rc_zero "second release (other dir)" $RC
cmp -s "$D/manifest.json" "$OUTD/$V/manifest.json" && pass "manifest byte-identical for identical inputs" || fail "manifest determinism"
cmp -s "$D/RELEASE-NOTES.md" "$OUTD/$V/RELEASE-NOTES.md" && pass "notes byte-identical for identical inputs" || fail "notes determinism"
# 2b comment-only edit of config.mk and .config: manifest unchanged
OUTD=$SBX/out3; mkdir -p "$OUTD"
printf '# other comment\n\nCONFIG_NAME="note home /home/zz-fake-user/x"\nCONFIG_LOG_LEVEL=3\nCONFIG_A=y\n' > "$SBX/build/config.mk"; rel
cmp -s "$D/manifest.json" "$OUTD/$V/manifest.json" && pass "comment/order-only config edit leaves manifest identical" || fail "config noise changed manifest"
OUTD=$SBX/out4; mkdir -p "$OUTD"; sed -i 's/LOG_LEVEL=3/LOG_LEVEL=4/' "$SBX/build/config.mk"; rel
[ "$(jq_ "$D/manifest.json" "d['config']['sha256']")" != "$(jq_ "$OUTD/$V/manifest.json" "d['config']['sha256']")" ] && pass "value change changes config hash" || fail "value change changes hash"
sed -i 's/LOG_LEVEL=4/LOG_LEVEL=3/' "$SBX/build/config.mk"; unset OUTD

# 2c epoch: always recorded, defaults to the HEAD commit time, equals version.sh --epoch
assert_eq "manifest records SOURCE_DATE_EPOCH" 1700000000 "$(jq_ "$D/manifest.json" "d['source_date_epoch']")"
OUTD=$SBX/oute; mkdir -p "$OUTD"; rel SOURCE_DATE_EPOCH=; assert_rc_zero "release without SOURCE_DATE_EPOCH" $RC; VE=$(printf '%s\n' "$OUT_TXT" | tail -1)
assert_eq "epoch defaults to HEAD commit time" "$(G -C "$SBX/repo" log -1 --format=%ct)" "$(jq_ "$OUTD/$VE/manifest.json" "d['source_date_epoch']")"
assert_eq "version.sh --epoch agrees" "$(G -C "$SBX/repo" log -1 --format=%ct)" "$(env -u SOURCE_DATE_EPOCH "$SBX/repo/scripts/version.sh" --epoch)"
assert_eq "version.sh --epoch honors SOURCE_DATE_EPOCH" 1700000000 "$(SOURCE_DATE_EPOCH=1700000000 "$SBX/repo/scripts/version.sh" --epoch)"
assert_contains "notes say the kernel is inside the ISO" "$(cat "$OUTD/$VE/RELEASE-NOTES.md")" "is inside the ISO"
unset OUTD

# 2d modes are fixed (0755 dirs, 0644 files) whatever the umask; notes list is capped
OUTD=$SBX/outm; mkdir -p "$OUTD"; ( umask 077; rel ); assert_rc_zero "release under umask 077" $RC; VM=$(printf '%s\n' "$OUT_TXT" | tail -1)
assert_eq "version dir mode" 755 "$(stat -c %a "$OUTD/$VM")"
assert_eq "file modes" "644" "$(for f in "$OUTD/$VM"/*; do stat -c %a "$f"; done | sort -u | tr '\n' ' ' | sed 's/ $//')"
( umask 0 ; OUTD=$SBX/outm0; mkdir -p "$OUTD"; rel; assert_eq "file modes under umask 0" "644" "$(for f in "$OUTD/$VM"/*; do stat -c %a "$f"; done | sort -u | tr '\n' ' ' | sed 's/ $//')" )
for i in 1 2 3 4 5 6; do G -C "$SBX/repo" commit -q --allow-empty -m "bulk commit $i"; done; push
OUTD=$SBX/outn; mkdir -p "$OUTD"; rel RELEASE_NOTES_MAX=3; assert_rc_zero "release with RELEASE_NOTES_MAX=3" $RC; VN=$(printf '%s\n' "$OUT_TXT" | tail -1)
N=$(cat "$OUTD/$VN/RELEASE-NOTES.md")
assert_contains "newest commit listed" "$N" "bulk commit 6"; assert_contains "3rd newest listed" "$N" "bulk commit 4"
assert_not_contains "4th newest not listed" "$N" "bulk commit 3"
assert_contains "says how many are not listed" "$N" "(4 earlier commits not listed)"
assert_eq "newest first" "bulk commit 6" "$(printf '%s\n' "$N" | grep -m1 'bulk commit' | sed 's/^- [0-9a-f]* //')"
OUTD=$SBX/outn0; mkdir -p "$OUTD"; rel RELEASE_NOTES_MAX=0; assert_rc_zero "RELEASE_NOTES_MAX=0 releases" $RC
assert_contains "max 0 lists none" "$(cat "$OUTD/$(printf '%s\n' "$OUT_TXT" | tail -1)/RELEASE-NOTES.md")" "earlier commits not listed"
OUTD=$SBX/outb; mkdir -p "$OUTD"
for bad in abc -1 1.5 ""; do rel RELEASE_NOTES_MAX="$bad"; [ "$bad" = "" ] && assert_rc_zero "empty RELEASE_NOTES_MAX uses default" $RC || assert_eq "RELEASE_NOTES_MAX='$bad' rejected (2)" 2 $RC; done
OUTD=$SBX/outd; mkdir -p "$OUTD"; rel; assert_rc_zero "default cap release" $RC
assert_not_contains "default cap does not hide short history" "$(cat "$OUTD/$(printf '%s\n' "$OUT_TXT" | tail -1)/RELEASE-NOTES.md")" "not listed"
unset OUTD

# 3 leak test (fake user, fake hostname, real $HOME and real hostname, /home/, remote URL)
for f in manifest.json RELEASE-NOTES.md SHA256SUMS; do
  for pat in "zz-fake-user" "zz-fake-host" "/home/" "secret-repo" "secret-org" "example.invalid"; do
    grep -qF -- "$pat" "$D/$f" && fail "$f leaks '$pat'" || pass "$f has no '$pat'"
  done
  [ -n "$HOME" ] && { grep -qF -- "$HOME" "$D/$f" && fail "$f leaks real HOME" || pass "$f has no real HOME"; }
  h=$(hostname 2>/dev/null); [ -n "$h" ] && { grep -qiw -- "$h" "$D/$f" && fail "$f leaks real hostname" || pass "$f has no real hostname"; }
done
assert_contains "paths were scrubbed, not dropped" "$(cat "$D/manifest.json")" "<home>"

# 4 refusals leave nothing behind
OUTD=$SBX/outr; mkdir -p "$OUTD"
rel TEST_STATUS=1; assert_eq "TEST_STATUS=1 refuses (1)" 1 $RC; assert_eq "  wrote nothing" 0 "$(nrel)"
rel TEST_STATUS=2; assert_eq "TEST_STATUS=2 refuses (1)" 1 $RC
rel AXV_TEST_JSON="$SBX/bad.json"; assert_eq "a failing case refuses (1)" 1 $RC; assert_contains "  names the case" "$OUT_TXT" "boot-smoke"; assert_eq "  wrote nothing" 0 "$(nrel)"
echo '{"schema":1,"ok":true,"cases":[]}' > "$SBX/empty.json"; rel AXV_TEST_JSON="$SBX/empty.json"; assert_eq "zero cases refuses (1)" 1 $RC
echo 'not json' > "$SBX/junk.json"; rel AXV_TEST_JSON="$SBX/junk.json"; assert_eq "garbage test file is an input error (2)" 2 $RC
rel TEST_STATUS=; assert_eq "empty TEST_STATUS is a usage error (2)" 2 $RC
OUT_TXT=$(env -i PATH="$PATH" HOME=/home/zz-fake-user AXV_BUILD="$SBX/build" AXV_CONFIG="$SBX/dotconfig" AXV_OUT="$OUTD" AXV_TEST_JSON="$SBX/good.json" sh "$SBX/repo/scripts/release.sh" 2>&1); assert_eq "missing TEST_STATUS is a usage error (2)" 2 $?
rel AXV_OUT=relative/out; assert_eq "relative AXV_OUT rejected (2)" 2 $RC
rel AXV_BUILD="$SBX/nope"; assert_eq "missing build dir inputs rejected (2)" 2 $RC
rel AXV_OUT="$SBX/does-not-exist"; assert_eq "missing AXV_OUT dir rejected (2)" 2 $RC
assert_eq "refusals wrote nothing" 0 "$(nrel)"

# 5 dirty tree
echo change >> "$SBX/repo/README"
rel; assert_eq "dirty tree refused (1)" 1 $RC; assert_contains "  says dirty" "$OUT_TXT" "dirty"; assert_eq "  wrote nothing" 0 "$(nrel)"
rel ALLOW_DIRTY=1; assert_rc_zero "ALLOW_DIRTY=1 releases" $RC; VD=$(printf '%s\n' "$OUT_TXT" | tail -1)
case $VD in *-dirty) pass "version ends in -dirty ($VD)";; *) fail "version -dirty" "$VD";; esac
assert_eq "manifest dirty true" True "$(jq_ "$OUTD/$VD/manifest.json" "d['git']['dirty']")"
G -C "$SBX/repo" checkout -q README; OUTD=$SBX/outp; mkdir -p "$OUTD"

# 6 unpushed
G -C "$SBX/repo" commit -q --allow-empty -m "local only commit"
rel; assert_eq "HEAD not on origin/main refused (1)" 1 $RC; assert_contains "  tells to fetch" "$OUT_TXT" "run git fetch; HEAD is not on origin/main"; assert_eq "  wrote nothing" 0 "$(nrel)"
rel ALLOW_UNPUSHED=1; assert_rc_zero "ALLOW_UNPUSHED=1 releases" $RC; VU=$(printf '%s\n' "$OUT_TXT" | tail -1)
case $VU in *-unpushed) pass "version ends in -unpushed ($VU)";; *) fail "version -unpushed" "$VU";; esac
assert_eq "manifest reproducible_from_origin false" False "$(jq_ "$OUTD/$VU/manifest.json" "d['reproducible_from_origin']")"
G -C "$SBX/repo" update-ref -d refs/remotes/origin/main; OUTD=$SBX/outq; mkdir -p "$OUTD"
rel; assert_eq "unknown origin/main refused (1)" 1 $RC
push; OUTD=$SBX/out; rel; assert_rc_zero "release after push" $RC; V2=$(printf '%s\n' "$OUT_TXT" | tail -1)

# 7 previous release: notes list only the commits since it
assert_contains "notes name the previous release" "$(cat "$OUTD/$V2/RELEASE-NOTES.md")" "$V"
assert_contains "notes include the new commit" "$(cat "$OUTD/$V2/RELEASE-NOTES.md")" "local only commit"
assert_not_contains "notes leave out older commits" "$(cat "$OUTD/$V2/RELEASE-NOTES.md")" "first commit"

# 8 never overwrite
echo keep > "$OUTD/$V2/marker"; rel; assert_eq "existing version dir refused (1)" 1 $RC
assert_eq "  existing dir untouched" keep "$(cat "$OUTD/$V2/marker")"
assert_eq "  no staging left" "" "$(find "$OUTD" -maxdepth 1 -name '.stage.*')"

# 9 writes only inside AXV_OUT
assert_eq "repo tree untouched at the end" "" "$(G -C "$SBX/repo" status --porcelain --ignored)"
assert_eq "build dir untouched" "axiovarn.iso config.mk kernel.elf" "$(ls "$SBX/build" | tr '\n' ' ' | sed 's/ $//')"
finish
