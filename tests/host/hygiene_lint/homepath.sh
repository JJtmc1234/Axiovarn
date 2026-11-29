#!/bin/sh
# SPDX-License-Identifier: MIT
# Home-path hygiene: no real user name in a committed path literal (/home/<name>, /Users/<name>, C:\Users\<name>).
# usage: homepath.sh            scan every tracked file (not agents/, not lint fixtures)
#        homepath.sh --scan F   scan one file (used by run.sh on fixtures)
# Exit 0 clean, 1 hit. Only names in FAKE below are allowed (fake values for tests and examples). Add to FAKE only for a clearly fake name.
set -u
cd "$(dirname "$0")/../../.." || exit 2
command -v rg >/dev/null 2>&1 || { echo "rg missing"; exit 77; }
FAKE='user|someone|u|alice|bob|example|nobody|zz-fake-user|Public|Default'
PAT='(/home/|/Users/|[A-Za-z]:[\\/]+Users[\\/]+)[A-Za-z0-9._][A-Za-z0-9._-]*'
filter() { awk -v fake="^($FAKE)\$" '{ m=$0; sub(/^[^:]*:[0-9]+:/, "", m); n=m; sub(/^.*[\/\\]/, "", n); if (n !~ fake) print }'; }
if [ "${1:-}" = "--scan" ]; then
	out=$(rg -n -o -H -e "$PAT" -- "$2" 2>/dev/null | filter)
else
	out=$(git ls-files -z -- . ':!agents' ':!tests/host/hygiene_lint/fixtures' | xargs -0 rg -n -o -H -e "$PAT" -- 2>/dev/null | filter)
fi
if [ -n "$out" ]; then echo "$out" | sed 's/^/HOMEPATH /'; echo "homepath lint: real-looking home path found; use /home/user, C:\\Users\\user, /Users/user or \$HOME"; exit 1; fi
echo "homepath lint: clean"
