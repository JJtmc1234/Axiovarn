#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Review agent/L09-W01..W14 (read-only, git only) for T015 rules compliance.
# usage: review-branches.sh [base=main]   Prints "WNN: problem" lines; exit 1 if any.
set -u
base=${1:-main}; bad=0
report() { echo "$1: $2"; bad=1; }
for n in $(seq -w 1 14); do
  w="W$n"; br="agent/L09-$w"
  git rev-parse -q --verify "$br" >/dev/null || { report $w "branch $br missing"; continue; }
  "$(dirname "$0")/check-private-data.sh" --branch "$br" 2>&1 | rg -v 'patterns loaded|^check-private-data: clean' | sed "s/^/$w: /" | rg . && bad=1
  git merge-base --is-ancestor "$base" "$br" || report $w "does not contain current $base (merge main)"
  while IFS= read -r f; do
    case "$f" in
      agents/*) continue;;   # merged sibling status files are not a layout problem
      docs/installer/*|tools/installer/*|tests/installer/*) ;;
      *) report $w "touches file outside its layout: $f";;
    esac
    case "$f" in
      *.json|*.gitignore|*.md|*.txt|*.asc) ;;
      tools/*|tests/*|*.sh|*.py|*.c|*.h)
        git show "$br:$f" 2>/dev/null | head -5 | rg -q 'SPDX-License-Identifier:' || report $w "no SPDX line in $f";;
    esac
    git show "$br:$f" 2>/dev/null | rg -n 'SPDX-License-Identifier:.*(syscall|exception|Linux-syscall-note)' >/dev/null && report $w "forbidden syscall-exception SPDX in $f"
    # real device access in code (docs may mention these as examples)
    case "$f" in tools/*|tests/*)
      git show "$br:$f" 2>/dev/null | rg -n '/dev/(nvme|sd[a-z]|vd[a-z]|hd[a-z]|mmcblk)' | rg -v '^\s*[0-9]+:\s*#' | rg -v 'refus|reject|deny|forbid|never|assert|must not|not allowed|fake|test|guard|\"' >/dev/null && report $w "possible real device path in $f (check manually)";;
    esac
    git show "$br:$f" 2>/dev/null | rg -n 'S7[A-Z0-9]{13}' >/dev/null && report $w "real-looking disk serial appears in $f"
  done < <(git diff --name-only "$base...$br")
  git log --format='%ae' "$base..$br" | sort -u | rg -v 'noreply|jjtmcmultiversal' >/dev/null && : 
done
exit $bad
