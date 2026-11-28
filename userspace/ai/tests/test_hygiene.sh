#!/bin/sh
# SPDX-License-Identifier: MIT
# test_hygiene.sh (T040, L13-W06): hygiene scan of every file under userspace/ai
# (build/ excluded). HOST-TESTED only. Checks: SPDX line, no em or en dashes, no
# personal home paths, no email addresses, no secret-looking strings. Patterns are
# assembled from pieces so this file does not match its own scans.
set -u
here=$(cd "$(dirname "$0")/.." && pwd)
fail=0
files=$(find "$here" -path "$here/build" -prune -o -type f -print | sort)
[ -n "$files" ] || { echo "FAIL: no files found under $here"; exit 1; }

bad() { echo "FAIL: $1: $2"; fail=1; }

emdash=$(printf '\342\200\224')
endash=$(printf '\342\200\223')
homepath='/home''/jj'
email='[A-Za-z0-9._%+-]+@[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)*\.[A-Za-z]{2,}'
secrets='BEGIN [A-Z ]*PRIV''ATE KEY|AKIA[0-9A-Z]{16}|gh[pousr]_[A-Za-z0-9]{20,}|sk-[A-Za-z0-9]{20,}|xox[baprs]-[A-Za-z0-9-]{10,}|(pass''word|pass''wd|sec''ret|api[_-]?key|auth[_-]?token|access[_-]?token)[[:space:]]*[=:][[:space:]]*[^[:space:]]{4,}'

for f in $files; do
  rel=${f#"$here"/}
  grep -q 'SPDX-License-Identifier:' "$f" || bad "$rel" "missing SPDX-License-Identifier line"
  LC_ALL=C grep -q -e "$emdash" -e "$endash" "$f" && bad "$rel" "em or en dash"
  grep -q -F "$homepath" "$f" && bad "$rel" "personal home path"
  grep -q -E "$email" "$f" && bad "$rel" "email address"
  grep -q -i -E "$secrets" "$f" && bad "$rel" "secret-looking string"
done

n=$(printf '%s\n' "$files" | wc -l)
if [ $fail -eq 0 ]; then echo "test_hygiene: PASS ($n files scanned, HOST-TESTED)"; exit 0; fi
exit 1
