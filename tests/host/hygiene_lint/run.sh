#!/bin/sh
# SPDX-License-Identifier: MIT
# tests/host/run-all.sh entry (L05-W08): the hygiene lint (lint.sh) on fixtures, mutation proof per rule, and a sentinel test.
# Fixtures are plain *.txt files, never executable and never run; lint.sh only reads them. Exit 0 pass, 77 skip.
set -u
cd "$(dirname "$0")/../../.." || exit 2
: "${AX_TMP:?run.sh must be started by tests/host/run-all.sh (AX_TMP unset)}"
command -v rg >/dev/null 2>&1 || { echo "rg missing"; exit 77; }
A=$(cd "$AX_TMP" && pwd -P); L=tests/host/hygiene_lint; fx=$L/fixtures; fail=0
ok() { echo "AXV-TEST PASS hygiene_lint.$1"; }
no() { echo "AXV-TEST FAIL hygiene_lint.$1"; fail=1; }
if [ -z "${AXV_LINT_ONLY_MINI:-}" ]; then   # (nested runs of the git-isolation test below only need the mini-repo part)
# each bad fixture must FAIL with its class; each good one must pass
for f in $fx/bad_*.txt; do
	n=$(basename "$f" .txt); c=$(echo "$n" | cut -d_ -f2)
	out=$(TMPDIR="$A" sh $L/lint.sh --scan "$f" 2>&1); rc=$?
	if [ "$rc" != 0 ] && echo "$out" | rg -q " $c .* NEW"; then ok "$n-fails-as-$c"; else no "$n-fails-as-$c (rc=$rc)"; fi
	# mutation proof: the rule switched off lets the bad fixture through (so the fixture test above really depends on it)
	out=$(AXV_LINT_DISABLE=$c TMPDIR="$A" sh $L/lint.sh --scan "$f" 2>&1); rc=$?
	if [ "$rc" = 0 ]; then ok "mutation-rule-$c-disabled-passes-$n"; else no "mutation-rule-$c-disabled-passes-$n (rc=$rc: another rule also caught it, fixture not isolating)"; fi
done
for f in $fx/good_*.txt; do
	n=$(basename "$f" .txt); out=$(TMPDIR="$A" sh $L/lint.sh --scan "$f" 2>&1); rc=$?
	if [ "$rc" = 0 ]; then ok "$n-passes"; else no "$n-passes (rc=$rc: $out)"; fi
done
fi
# allowlist semantics on a scratch mini repo (lint.sh resolves its repo root from its own location, so copy it there)
M=$(mktemp -d "$A/mini.XXXXXX") || exit 2; mkdir -p "$M/$L" "$M/t"; cp $L/lint.sh "$M/$L/"; : > "$M/$L/allowlist.txt"
printf '#!/bin/sh\nrm -rf "$BUILD"\n' > "$M/t/s.sh"
# The mini repo must be a repo of its own: every git call is `git -C "$M"` with the inherited GIT_* variables removed, so a mini
# dir that lives INSIDE another work tree (AX_TMP in a worktree) can never stage files in that outer repo's index.
gitm() { env -u GIT_DIR -u GIT_WORK_TREE -u GIT_INDEX_FILE git -C "$M" "$@"; }
if [ "${AXV_LINT_UNSAFE_MINI:-0}" = 1 ]; then      # test hook for the mutation proof: the OLD, unsafe form (cwd-relative git, no init when an outer repo answers)
	mini() { (cd "$M" && git ls-files >/dev/null 2>&1 || git init -q . ; git add -A; TMPDIR="$A" sh $L/lint.sh "$@" 2>&1); }
else
	gitm init -q
	mini() { gitm add -A; (cd "$M" && env -u GIT_DIR -u GIT_WORK_TREE -u GIT_INDEX_FILE TMPDIR="$A" sh $L/lint.sh "$@" 2>&1); }
fi
out=$(mini); rc=$?; [ "$rc" != 0 ] && echo "$out" | rg -q 'NEW' && ok mini-unlisted-hit-fails || no "mini-unlisted-hit-fails (rc=$rc)"
mini --regen >/dev/null; rc=0; mini >/dev/null || rc=$?; [ "$rc" != 0 ] && ok mini-regen-marks-new-and-still-fails || no mini-regen-marks-new-and-still-fails
sed -i 's/:NEW:unassigned:[^:]*:unreviewed/:KNOWN:T:2999-01-01:test/' "$M/$L/allowlist.txt"
out=$(mini); rc=$?; [ "$rc" = 0 ] && echo "$out" | rg -q '^WARN .*KNOWN' && ok mini-reviewed-known-entry-warns-and-passes || no "mini-known-entry (rc=$rc)"
printf '\n\n#!/bin/sh\nrm -rf "$BUILD"\n' > "$M/t/s.sh"      # line shift: same text, other line
out=$(mini); rc=$?; [ "$rc" = 0 ] && ok mini-line-shift-still-passes || no "mini-line-shift-still-passes (rc=$rc: $out)"
printf '#!/bin/sh\nrm -rf "$BUILD"\nrm -rf "$BUILD"/new\n' > "$M/t/s.sh"
out=$(mini); rc=$?; [ "$rc" != 0 ] && echo "$out" | rg -q '^HIT .* NEW' && ok mini-new-rm-rf-fails || no "mini-new-rm-rf-fails (rc=$rc)"
printf '#!/bin/sh\necho fixed\n' > "$M/t/s.sh"
out=$(mini); rc=$?; [ "$rc" = 0 ] && echo "$out" | rg -q '^WARN .*FIXED' && ok mini-fixed-entry-is-warn-not-fail || no "mini-fixed-entry (rc=$rc: $out)"
mini --regen >/dev/null; ! rg -q 't/s.sh' "$M/$L/allowlist.txt" && ok mini-regen-drops-fixed-entry || no mini-regen-drops-fixed-entry
rm -rf -- "$M"      # our own mktemp dir
[ -n "${AXV_LINT_ONLY_MINI:-}" ] && exit $fail
# the suite must never touch a repo index it does not own: run the mini-repo part with AX_TMP INSIDE a scratch outer repo and compare
# the outer repo's index and status before/after; the unsafe form (AXV_LINT_UNSAFE_MINI=1) must be DETECTED (index changed)
O=$(mktemp -d "$A/outer.XXXXXX") || exit 2
gito() { env -u GIT_DIR -u GIT_WORK_TREE -u GIT_INDEX_FILE git -C "$O" "$@"; }
gito init -q; : > "$O/f"; gito add f; gito -c user.name=scratch -c user.email=scratch@example.invalid commit -qm scratch; mkdir -p "$O/_ax"
snap() { { gito status --porcelain; gito ls-files --stage; } | md5sum; }
b=$(snap); env -u GIT_DIR -u GIT_WORK_TREE -u GIT_INDEX_FILE AXV_LINT_ONLY_MINI=1 AX_TMP="$O/_ax" sh "$0" >"$A/outer-safe.out" 2>&1; rcs=$?; a=$(snap)
if [ "$b" = "$a" ] && [ "$rcs" = 0 ]; then ok outer-repo-index-unchanged-by-suite; else no "outer-repo-index-unchanged-by-suite (rc=$rcs)"; fi
b=$(snap); env -u GIT_DIR -u GIT_WORK_TREE -u GIT_INDEX_FILE AXV_LINT_UNSAFE_MINI=1 AXV_LINT_ONLY_MINI=1 AX_TMP="$O/_ax" sh "$0" >"$A/outer-unsafe.out" 2>&1; a=$(snap)
if [ "$b" != "$a" ]; then ok mutation-unsafe-git-form-touches-outer-index-is-detected; else no mutation-unsafe-git-form-touches-outer-index-is-detected; fi
rm -rf -- "$O"      # our own mktemp dir
# python files are scanned for class B only: the bad_B_py_* fixtures copied to *.py must FAIL, the good python one must pass
PY=$(mktemp -d "$A/py.XXXXXX") || exit 2
for f in $fx/bad_B_py_*.txt $fx/bad_B_xdg_form.txt; do
	n=$(basename "$f" .txt); cp "$f" "$PY/$n.py"
	out=$(TMPDIR="$A" sh $L/lint.sh --scan "$PY/$n.py" 2>&1); rc=$?
	if [ "$rc" != 0 ] && echo "$out" | rg -q ' B .* NEW'; then ok "$n-as-py-fails-as-B"; else no "$n-as-py-fails-as-B (rc=$rc)"; fi
	out=$(AXV_LINT_DISABLE=B TMPDIR="$A" sh $L/lint.sh --scan "$PY/$n.py" 2>&1); rc=$?
	if [ "$rc" = 0 ]; then ok "mutation-rule-B-disabled-passes-$n-py"; else no "mutation-rule-B-disabled-passes-$n-py"; fi
done
cp "$fx/py_good_other_classes_not_applied.txt" "$PY/good.py"
out=$(TMPDIR="$A" sh $L/lint.sh --scan "$PY/good.py" 2>&1); rc=$?; [ "$rc" = 0 ] && ok py_good_other_classes_not_applied-passes || no "py_good_other_classes_not_applied-passes (rc=$rc)"
rm -rf -- "$PY"      # our own mktemp dir
# home-path rule (homepath.sh): a real-looking /home/<name>, /Users/<name> or C:\\Users\\<name> fails, fake names pass, the repo is clean
for f in $fx/hp_bad_*.txt; do
	n=$(basename "$f" .txt)
	if sh $L/homepath.sh --scan "$f" >/dev/null 2>&1; then no "$n-fails"; else ok "$n-fails"; fi
done
for f in $fx/hp_good_*.txt; do
	n=$(basename "$f" .txt)
	if sh $L/homepath.sh --scan "$f" >/dev/null 2>&1; then ok "$n-passes"; else no "$n-passes"; fi
done
if sh $L/homepath.sh >/dev/null 2>&1; then ok homepath-repo-scan-clean; else no homepath-repo-scan-clean; sh $L/homepath.sh | head; fi
# fixtures must not be executable
[ -z "$(find $fx -type f -perm /111)" ] && ok fixtures-not-executable || no fixtures-not-executable
# the real repo scan: every hit is allowlisted (NEW/EXPIRED/STALE would be red), nothing printed as NEW
out=$(TMPDIR="$A" sh $L/lint.sh 2>&1); rc=$?
if [ "$rc" = 0 ] && ! echo "$out" | rg -q '^(STALE|HIT .* (NEW|EXPIRED))'; then ok repo-scan-clean-with-allowlist; else no "repo-scan-clean-with-allowlist (rc=$rc)"; echo "$out" | rg '^(STALE|HIT .* (NEW|EXPIRED))' | head -20; fi
echo "$out" | rg '^(WARN|lint:)' | tail -1
# sentinel: the lint writes nothing outside its own mktemp dir, and never touches the caller's TMPDIR contents
S="$A/lint-caller"; mkdir -p "$S"; : > "$S/SENTINEL"; before=$(git status --porcelain | sort | md5sum)
TMPDIR="$S" sh $L/lint.sh >/dev/null 2>&1
after=$(git status --porcelain | sort | md5sum)
if [ -f "$S/SENTINEL" ] && [ "$(ls -A "$S" | wc -l)" = 1 ]; then ok sentinel-caller-dir-untouched-and-no-leftovers; else no "sentinel-caller-dir ($(ls -A "$S" | tr '\n' ' '))"; fi
[ "$before" = "$after" ] && ok writes-nothing-in-repo || no writes-nothing-in-repo
exit $fail
