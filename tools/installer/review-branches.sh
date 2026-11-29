#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Review agent/L09-W01..W14 (read-only, git only) for T015 rules compliance.
# usage: review-branches.sh [base=main] [suffix]   Prints "WNN: problem" lines; exit 1 if any.
#   suffix "-T038" reviews agent/L09-W01-T038..W14-T038 and also requires single-parent commits
#   (no merges), no pyc/binary files, and no executable ELF/zip-like blobs.
set -u
base=${1:-main}; suffix=${2:-}; bad=0
pd="PR_SET_DUM""PABLE"; pg="PR_GET_DUM""PABLE"
forbid_spdx="SPDX-License-Identifier:.*(sys""call|exce""ption|Linux-sys""call-note)"
report() { echo "$1: $2"; bad=1; }
for n in $(seq -w 1 14); do
  w="W$n"; br="agent/L09-$w$suffix"
  git rev-parse -q --verify "$br" >/dev/null || { report $w "branch $br missing"; continue; }
  "$(dirname "$0")/check-private-data.sh" --branch "$br" 2>&1 | rg -v 'patterns loaded|^check-private-data: clean' | sed "s/^/$w: /" | rg . && bad=1
  if [ -n "$suffix" ]; then
    git rev-list --merges "$base..$br" | rg -q . && report $w "merge commit on branch (single parent required)"
    git diff --numstat "$base...$br" | awk '$1=="-"{print $3}' | while IFS= read -r f; do echo "$w: binary file in diff: $f"; done | rg . && bad=1
    git diff --name-only "$base...$br" | rg '(\.pyc$|__pycache__|\.(img|iso|o|so|bin)$)' | sed "s/^/$w: forbidden artifact: /" | rg . && bad=1
  fi
  if [ -n "$suffix" ]; then
    # core-dump rules (Archie): execve resets dumpable, so only the test binary itself may set it.
    while IFS= read -r f; do
      case "$f" in
        tests/*.c|tests/*/*.c|tests/*/*/*.c)
          # proof accepted: constructor + the prctl dumpable flag in the file, OR an include of nodump.*, OR a script
          # (on the branch or on base) that links nodump.c and names this file or its directory.
          src=$(git show "$br:$f"); ok=0
          { printf '%s' "$src" | rg -q "$pd" && printf '%s' "$src" | rg -q 'constructor'; } && ok=1
          printf '%s' "$src" | rg -q '#\s*include\s*"nodump\.[ch]"' && ok=1
          if [ $ok = 0 ]; then
            for rev in "$br" "$base"; do
              git grep -l 'nodump' "$rev" -- 'tests/*.sh' 'tools/*.sh' 2>/dev/null | sed "s/^[^:]*://" | while IFS= read -r sc; do
                git show "$rev:$sc" | rg -qF -e "$f" -e "$(dirname "$f")/" && echo hit
              done | rg -q hit && ok=1
            done
          fi
          [ $ok = 1 ] || report $w "compiled test without nodump proof (constructor with the prctl dumpable flag, include nodump.h, or linked nodump.c): $f";;
      esac
      case "$f" in *.py)
        # ctypes loads (agreed with W15): any .py with CDLL( / cdll. needs the prctl dumpable call, or (tests only)
        # the _paths nodump helper. Product code under tools/installer must set it AND read it back (the get flag)
        # before the first CDLL load of anything but None (libc itself, used to call prctl).
        pysrc=$(git show "$br:$f")
        if printf '%s\n' "$pysrc" | rg -q -P '^(?!\s*#).*\b(CDLL\((?!\s*None\s*\))|cdll\.\w)'; then
          setl=$(printf '%s\n' "$pysrc" | rg -n -P "^(?!\s*#).*prctl\(\s*($pd|4\s*,)" | head -1 | cut -d: -f1)
          getl=$(printf '%s\n' "$pysrc" | rg -n -P "^(?!\s*#).*prctl\(\s*($pg|3\s*,)" | head -1 | cut -d: -f1)
          firstl=$(printf '%s\n' "$pysrc" | rg -n -P '^(?!\s*#).*\b(CDLL\((?!\s*None\s*\))|cdll\.\w)' | head -1 | cut -d: -f1)
          case "$f" in
            tools/installer/*)
              if [ -z "$setl" ] || [ -z "$getl" ]; then report $w "product ctypes code must call prctl set AND get dumpable before loading a library: $f"
              elif [ -n "$firstl" ] && { [ "$setl" -gt "$firstl" ] || [ "$getl" -gt "$firstl" ]; }; then report $w "dumpable set/read-back comes after the first CDLL load (line $firstl): $f"; fi;;
            *)
              if [ -z "$setl" ] && ! { printf '%s' "$pysrc" | rg -q '\b(from|import)\b.*_paths' && printf '%s' "$pysrc" | rg -qi 'nodump|nondump|no_dump|dumpable'; }; then
                report $w "ctypes load without the prctl set-dumpable call or the _paths nodump helper: $f"; fi;;
          esac
        fi;;
      esac
      case "$f" in *.sh|*.py|*.c|*.h)
        git show "$br:$f" | rg -n 'raise\(SIG(SEGV|ABRT|BUS|FPE|ILL)|kill\(.*SIG(SEGV|ABRT|BUS|FPE|ILL)|os\.abort|signal\.SIG(SEGV|ABRT|BUS|FPE|ILL)|kill +-(SEGV|ABRT|BUS|FPE|ILL|11|6|7|8|4)\b|fsanitize=[a-z,]*thread' | rg -v 'test_no_raw_open|review-branches' | sed "s|^|$w: $f: core-dump risk: |" | rg . && bad=1
        git show "$br:$f" | rg -n "$pd" | rg -q . && case "$f" in *.sh|*.py) { git show "$br:$f" | rg -q 'CDLL\(|cdll\.'; } || { git show "$br:$f" | rg -q '\bexec(v|l|ve|vp)?\b|subprocess|os\.exec' && report $w "dumpable set in a wrapper that execs (execve resets it): $f";};; esac;;
      esac
    done < <(git diff --name-only "$base...$br")
  fi
  [ -n "$suffix" ] || git merge-base --is-ancestor "$base" "$br" || report $w "does not contain current $base (merge main)"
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
    git show "$br:$f" 2>/dev/null | rg -n "$forbid_spdx" >/dev/null && report $w "forbidden syscall-exception SPDX in $f"
    # real device access in code (docs may mention these as examples)
    case "$f" in tools/*|tests/*)
      git show "$br:$f" 2>/dev/null | rg -n '/dev/(nvme|sd[a-z]|vd[a-z]|hd[a-z]|mmcblk)' | rg -v '^\s*[0-9]+:\s*#' | rg -v 'refus|reject|deny|forbid|never|assert|must not|not allowed|fake|test|guard|\"' >/dev/null && report $w "possible real device path in $f (check manually)";;
    esac
    git show "$br:$f" 2>/dev/null | rg -n 'S7[A-Z0-9]{13}' >/dev/null && report $w "real-looking disk serial appears in $f"
  done < <(git diff --name-only "$base...$br")
  git log --format='%ae' "$base..$br" | sort -u | rg -v 'noreply|jjtmcmultiversal' >/dev/null && : 
done
exit $bad
