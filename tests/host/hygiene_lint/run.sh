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
