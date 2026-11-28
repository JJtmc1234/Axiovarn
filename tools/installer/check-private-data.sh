#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Fail if the real disk serial numbers (or fragments of them) of THIS machine appear in a tree or a git branch.
# The serials are never written into the repo: patterns are derived at run time, in memory-backed-free
# scratch, from the names in /dev/disk/by-id (a directory listing only: no device is opened), plus a generic
# Samsung-style serial regex, plus optional extra literals from $AXIOVARN_PRIVATE_PATTERNS (a local-only file,
# default ~/.config/axiovarn/private-patterns.local, one literal per line, never committed).
# Output NEVER prints matching text, only file names (and branch). Case-insensitive.
# usage: check-private-data.sh [--branch REF] [DIR]     exit 0 clean, 1 found, 2 setup problem
set -u
umask 077
if [ "${1:-}" = "--selftest" ]; then
  me=$(readlink -f "$0"); d=$(mktemp -d -p "${AXIOVARN_SCRATCH:-$HOME/.cache/axiovarn/scratch}" selftest.XXXXXX) || exit 2
  trap 'rm -rf "$d"' EXIT
  printf 'ZZTESTSERIAL99\n' > "$d/p.local"; printf 'a line with zztestserial99 inside\n' > "$d/bad.txt"; printf 'nothing here\n' > "$d/good.txt"
  mkdir "$d/clean"; cp "$d/good.txt" "$d/clean/"; fail=0
  out=$(AXIOVARN_PRIVATE_PATTERNS="$d/p.local" "$me" "$d" 2>&1); rc=$?
  [ $rc -eq 1 ] || { echo "selftest: expected rc 1 got $rc"; fail=1; }
  echo "$out" | rg -q 'bad.txt' || { echo "selftest: bad.txt not reported"; fail=1; }
  echo "$out" | rg -qi 'zztestserial' && { echo "selftest: output leaked matching text"; fail=1; }
  out=$(AXIOVARN_PRIVATE_PATTERNS="$d/p.local" "$me" "$d/clean" 2>&1); [ $? -eq 0 ] || { echo "selftest: clean tree flagged"; fail=1; }
  [ $fail -eq 0 ] && echo "selftest: ok (host-tested)"; exit $fail
fi
SC=${AXIOVARN_SCRATCH:-$HOME/.cache/axiovarn/scratch}; mkdir -p "$SC" || exit 2
pf=$(mktemp -p "$SC" pat.XXXXXX) || exit 2
trap 'rm -f "$pf"' EXIT
python3 -I - "$pf" "${AXIOVARN_PRIVATE_PATTERNS:-$HOME/.config/axiovarn/private-patterns.local}" <<'PY'
import os, re, sys
out, extra = sys.argv[1], sys.argv[2]
pats = set()
try:
    for name in os.listdir("/dev/disk/by-id"):
        for tok in re.findall(r"[A-Za-z0-9]+", name):
            if re.fullmatch(r"[A-Z][A-Z0-9]{9,19}", tok) and re.search(r"[0-9]", tok):
                pats.add(tok)                      # whole serial
                pats.add(tok[:4])                  # vendor-ish prefix (e.g. batch id)
                pats.update(re.findall(r"[0-9]{6,}", tok))   # numeric core
except OSError:
    pass
try:
    for l in open(extra):
        l = l.strip()
        if len(l) >= 4 and not l.startswith("#"): pats.add(l)
except OSError:
    pass
open(out, "w").write("\n".join(sorted(pats)) + "\n" if pats else "")
print("check-private-data: %d local patterns loaded%s" % (len(pats), "" if pats else " (NONE: by-id empty and no local file; only the generic regex runs)"), file=sys.stderr)
PY
bad=0
generic='\bS7[A-Z0-9]{13}\b'   # case-sensitive: real serials are upper case; avoids base64 noise
if [ "${1:-}" = "--branch" ]; then
  ref=$2
  hits=$( { git grep -I -l -E "$generic" "$ref" -- . ; [ -s "$pf" ] && git grep -I -i -l -F -f "$pf" "$ref" -- . ; } 2>/dev/null | sort -u )
else
  root=${1:-.}
  hits=$( { rg -l --no-messages -g '!.git' -e "$generic" "$root"; [ -s "$pf" ] && rg -i -l --no-messages -g '!.git' -F -f "$pf" "$root"; } | sort -u )
fi
if [ -n "$hits" ]; then
  echo "check-private-data: real-serial pattern found in (matching text not shown):"; echo "$hits" | sed 's/^/  /'; exit 1
fi
echo "check-private-data: clean"
