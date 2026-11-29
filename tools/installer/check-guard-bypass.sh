#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# INV-19(b): reject any write-capable open of a block device or disk image outside the
# write guard module (tools/installer/wguard/). Static, text-based, host-only. It
# never opens any device. Split with INV-19(a) (W10, tests/installer/static/test_no_raw_open.py).
# usage: check-guard-bypass.sh [--selftest] [ROOT=.]
# Exceptions live in tools/installer/guard-bypass-allow.txt: "path<TAB>reason" per line, reviewed in git.
# Also enforces the core-dump rule (see dumpscan below): compiled tests must self-set PR_SET_DUMPABLE 0.
# Limits: pattern based, cannot see dynamic mode strings or writes via helper programs. A pass is not proof.
set -u
here=$(cd "$(dirname "$0")" && pwd)
scan() {
  root=$1; allow="$root/tools/installer/guard-bypass-allow.txt"; bad=0
  files=$(cd "$root" && rg -l --no-messages -g '*.c' -g '*.h' -g '*.py' -g '*.sh' -g '*.rs' -g '*.go' \
          -g '!tools/installer/wguard/**' -g '!tools/installer/check-guard-bypass.sh' '.' tools/installer tests/installer 2>/dev/null | sort)
  pat='O_WRONLY|O_RDWR|\bpwrite6?4?\(|\bwritev\(|\bftruncate\(|fopen\([^,)]*, *"[wa][^"]*"|fopen\([^,)]*, *"[^"]*\+[^"]*"|\bdd\b[^#\n]*\bof=|\btruncate\b +-s|\bopen\([^)]*["'"'"'](r\+|w|a|x)b?\+?["'"'"']|mode *= *["'"'"'](r\+|w|a|x)|os\.pwrite|os\.truncate|\.write_bytes\(|\.write_text\(|[A-Za-z_]\w*\([^()]*, *["'"'"'](r\+b?|rb\+|wb?\+?|ab?\+?|xb?)["'"'"'] *\)|sgdisk|sfdisk|parted|mkfs\.|wipefs|losetup|\bmformat\b|\bmcopy\b|\bmmd\b|bios-install'
  for f in $files; do
    grep -qsF "$f	" "$allow" 2>/dev/null && continue
    hits=$(cd "$root" && rg -n --no-messages "$pat" "$f" | rg -v '^[0-9]+:\s*(#|//|\*)')
    [ -z "$hits" ] && continue
    case "$f" in tests/*)
      # test fixture that builds its own temp dir: not a failure, listed for spot checks (owner-attested)
      if (cd "$root" && rg -q 'mkdtemp|TemporaryDirectory|mktemp' "$f"); then echo "note: $f: fixture writes via its own temp dir (owner-attested, spot-check)"; continue; fi;;
    esac
    echo "$f: write-capable open/tool outside guard module:"; echo "$hits" | sed 's/^/    /'; bad=1
  done
  return $bad
}
# Core-dump rule (Archie/L09, 2026-11-28): a wrapper doing prctl then exec does NOT work (execve resets
# dumpable) and ulimit -c 0 does not stop the journal entry or popup. So:
#  C: every .c under tests/installer has a constructor calling PR_SET_DUMPABLE, or is built together with
#     nodump.c (another file under tests/installer names both this .c and nodump).
#  P: check-ctypes-dumpable.py (AST based): a .py that really loads a library (CDLL(x), x not None, or cdll.x)
#     must call prctl PR_SET_DUMPABLE before the load; product code under tools/installer must also read it
#     back with PR_GET_DUMPABLE before the first load. Tests may use the _paths nodump helper instead.
# Comment-only lines do not count. Text based: it proves a constructor is present, not that it runs.
dumpscan() {
  root=$1; bad=0
  strip() { rg -v '^\s*(//|#|\*|/\*)' "$1" 2>/dev/null; }
  cfiles=$(cd "$root" && rg -l --no-messages -g '*.c' '.' tests/installer 2>/dev/null | sort)
  for f in $cfiles; do
    body=$(cd "$root" && strip "$f")
    if echo "$body" | rg -q 'PR_SET_DUMPABLE' && echo "$body" | rg -q '__attribute__ *\(\( *constructor'; then continue; fi
    if echo "$body" | rg -q '#\s*include\s*"nodump\.[ch]"'; then continue; fi
    # linked proof: a script under tests/ or tools/ mentions nodump and names this file's full path or its directory
    # with a trailing "/" (a bare basename can match a different file of the same name, so it does not count)
    d="$(dirname "$f")/"
    if (cd "$root" && rg -l --no-messages -g '*.sh' -g '*.py' -g 'Makefile' -g '*.mk' 'nodump' tests tools 2>/dev/null \
        | while read -r g; do [ "$g" = "$f" ] && continue; strip "$g" | rg -q -F -e "$f" -e "$d" && echo "$g"; done | rg -q .); then continue; fi
    echo "$f: compiled test without a PR_SET_DUMPABLE constructor and not built with nodump.c"; bad=1
  done
  py=$("$here/check-ctypes-dumpable.py" "$root") || { echo "$py"; bad=1; }
  return $bad
}
selftest() {
  mkdir -p "${AXIOVARN_SCRATCH:-$HOME/.cache/axiovarn/scratch}"; t=$(mktemp -d -p "${AXIOVARN_SCRATCH:-$HOME/.cache/axiovarn/scratch}") || exit 2; trap 'rm -rf "$t"' EXIT
  mkdir -p "$t/tools/installer/wguard" "$t/tests/installer"
  echo 'int f(){ return open("x", O_WRONLY); }' > "$t/tools/installer/wguard/ok.c"       # inside guard: ignored
  echo 'import os; os.open(p, os.O_RDWR)' > "$t/tools/installer/bad1.py"
  echo 'dd if=/dev/zero of=img bs=1M' > "$t/tests/installer/bad2.sh"
  echo 'f = open(p, "rb")' > "$t/tools/installer/good.py"                                 # read-only: clean
  echo 'int g(){ return fopen(p,"r+") != 0; }' > "$t/tools/installer/bad3.c"
  echo 'f = open_image(p, "r+b")' > "$t/tools/installer/bad4.py"          # wrapper call with write mode
  echo 'f = open_image(p, "rb")' > "$t/tools/installer/good2.py"
  echo 'import tempfile; d = tempfile.mkdtemp(); open(d, "wb")' > "$t/tests/installer/fixture.py"   # temp-dir fixture: note only
  echo 'f = open(p, "wb")' > "$t/tools/installer/waived.py"
  printf 'tools/installer/waived.py\tfixture writer\n' > "$t/tools/installer/guard-bypass-allow.txt"
  raw=$(scan "$t"); rc=$?; out=$(echo "$raw" | rg -v '^note:'); fail=0
  [ $rc -eq 1 ] || { echo "selftest: expected rc 1, got $rc"; fail=1; }
  for must in bad1.py bad2.sh bad3.c bad4.py; do echo "$out" | rg -q "$must" || { echo "selftest: missed $must"; fail=1; }; done
  for mustnot in ok.c good.py good2.py waived.py fixture.py; do echo "$out" | rg -q "$mustnot" && { echo "selftest: false positive $mustnot"; fail=1; }; done
  # dumpable rule: synthetic good and bad fixtures
  d="$t/dump"; mkdir -p "$d/tests/installer/unit"
  u="$d/tests/installer/unit"; mkdir -p "$d/tests/installer/other"
  printf '#include <sys/prctl.h>\n__attribute__((constructor)) static void nd(void){ prctl(PR_SET_DUMPABLE,0); }\nint main(void){return 0;}\n' > "$u/good_ctor.c"
  printf 'int main(void){ return 0; }\n' > "$d/tests/installer/other/bad_plain.c"
  printf '// PR_SET_DUMPABLE constructor mentioned only in a comment\nint main(void){ return 0; }\n' > "$d/tests/installer/other/bad_comment.c"
  printf 'int main(void){ return 0; }\n' > "$u/linked.c"
  printf '__attribute__((constructor)) static void nd(void){ prctl(PR_SET_DUMPABLE,0); }\n' > "$u/nodump.c"
  printf '#!/bin/sh\ncc -o t tests/installer/unit/linked.c tests/installer/unit/nodump.c  # nodump\n' > "$u/build.sh"
  printf '#include "nodump.c"\nint main(void){ return 0; }\n' > "$u/inc.c"
  printf 'int main(void){ return 0; }\n' > "$d/tests/installer/other/linked.c"   # same basename, not named by full path: must be flagged
  printf 'import ctypes\nlib = ctypes.CDLL(p)\n' > "$u/bad_ctypes.py"
  printf 'import ctypes\n# PR_SET_DUMPABLE only in a comment\nlib = ctypes.CDLL(p)\n' > "$u/bad_ctypes_comment.py"
  printf 'import ctypes\nlibc = ctypes.CDLL(None)\nlibc.prctl(4, 0, 0, 0, 0)\nlib = ctypes.CDLL(p)\n' > "$u/good_ctypes.py"
  printf 'import ctypes\nfrom _paths import nodump\nnodump()\nlib = ctypes.CDLL(p)\n' > "$u/good_helper.py"
  printf 'import ctypes\nlibc = ctypes.CDLL(None)\nlibc.prctl(3, 0, 0, 0, 0)\n' > "$u/good_libc_only.py"
  mkdir -p "$d/tools/installer"
  printf 'import ctypes\nlibc = ctypes.CDLL(None)\nlibc.prctl(4, 0, 0, 0, 0)\nlib = ctypes.CDLL(p)\n' > "$d/tools/installer/bad_prod_noget.py"
  printf 'import ctypes\nlib = ctypes.CDLL(p)\nlibc = ctypes.CDLL(None)\nlibc.prctl(4, 0, 0, 0, 0)\nlibc.prctl(3, 0, 0, 0, 0)\n' > "$d/tools/installer/bad_prod_late.py"
  printf 'import ctypes\ndef nd():\n    libc = ctypes.CDLL(None)\n    libc.prctl(4, 0, 0, 0, 0)\n    if libc.prctl(3, 0, 0, 0, 0) != 0: raise SystemExit(1)\ndef load(p):\n    nd()\n    return ctypes.CDLL(p)\n' > "$d/tools/installer/good_prod.py"
  printf 'import os\nprint(1)\n' > "$u/plain.py"
  dout=$(dumpscan "$d"); drc=$?
  [ $drc -eq 1 ] || { echo "selftest: dumpscan expected rc 1, got $drc"; fail=1; }
  for must in bad_plain.c bad_comment.c bad_ctypes.py bad_ctypes_comment.py bad_prod_noget.py bad_prod_late.py other/linked.c; do echo "$dout" | rg -q "$must" || { echo "selftest: dumpscan missed $must"; fail=1; }; done
  for mustnot in good_ctor.c nodump.c unit/linked.c inc.c good_ctypes.py good_helper.py good_libc_only.py good_prod.py plain.py; do echo "$dout" | rg -q "/$mustnot:" && { echo "selftest: dumpscan false positive $mustnot"; fail=1; }; done
  rm -f "$u/bad_ctypes.py" "$u/bad_ctypes_comment.py" "$d/tools/installer/bad_prod_noget.py" "$d/tools/installer/bad_prod_late.py"; rm -rf "$t/dump/tests/installer/other"
  dumpscan "$d" >/dev/null || { echo "selftest: dumpscan fails on an all-good tree"; fail=1; }
  [ $fail -eq 0 ] && echo "selftest: ok (host-tested)"; exit $fail
}
[ "${1:-}" = "--selftest" ] && { "$here/check-private-data.sh" --selftest || exit 1; selftest; }
root=${1:-$here/../..}
scan "$root"; rc=$?
dumpscan "$root" || rc=1
"$here/check-private-data.sh" "$root" || rc=1
[ $rc -eq 0 ] && echo "check-guard-bypass: no write-capable opens outside the guard module (pattern based)"
exit $rc
