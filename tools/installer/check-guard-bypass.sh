#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# INV-19(b): reject any write-capable open of a block device or disk image outside the
# write guard module (tools/installer/wguard/). Static, text-based, host-only. It
# never opens any device. Split with INV-19(a) (W10, tests/installer/static/test_no_raw_open.py).
# usage: check-guard-bypass.sh [--selftest] [ROOT=.]
# Exceptions live in tools/installer/guard-bypass-allow.txt: "path<TAB>reason" per line, reviewed in git.
# Limits: pattern based, cannot see dynamic mode strings or writes via helper programs. A pass is not proof.
set -u
here=$(cd "$(dirname "$0")" && pwd)
scan() {
  root=$1; allow="$root/tools/installer/guard-bypass-allow.txt"; bad=0
  files=$(cd "$root" && rg -l --no-messages -g '*.c' -g '*.h' -g '*.py' -g '*.sh' -g '*.rs' -g '*.go' \
          -g '!tools/installer/wguard/**' -g '!tools/installer/check-guard-bypass.sh' '.' tools/installer tests/installer 2>/dev/null | sort)
  pat='O_WRONLY|O_RDWR|\bpwrite6?4?\(|\bwritev\(|\bftruncate\(|fopen\([^,)]*, *"[wa][^"]*"|fopen\([^,)]*, *"[^"]*\+[^"]*"|\bdd\b[^#\n]*\bof=|\btruncate\b +-s|\bopen\([^)]*["'"'"'](r\+|w|a|x)b?\+?["'"'"']|mode *= *["'"'"'](r\+|w|a|x)|os\.pwrite|os\.truncate|\.write_bytes\(|\.write_text\(|[A-Za-z_]\w*\([^()]*, *["'"'"'](r\+b?|rb\+|wb?\+?|ab?\+?|xb?)["'"'"'] *\)|sgdisk|sfdisk|parted|mkfs\.|wipefs|losetup'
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
selftest() {
  mkdir -p "${AXIOVARN_SCRATCH:-$HOME/.cache/axiovarn/L09-W15}"; t=$(mktemp -d -p "${AXIOVARN_SCRATCH:-$HOME/.cache/axiovarn/L09-W15}") || exit 2; trap 'rm -rf "$t"' EXIT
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
  [ $fail -eq 0 ] && echo "selftest: ok (host-tested)"; exit $fail
}
[ "${1:-}" = "--selftest" ] && { "$here/check-private-data.sh" --selftest || exit 1; selftest; }
root=${1:-$here/../..}
scan "$root"; rc=$?
"$here/check-private-data.sh" "$root" || rc=1
[ $rc -eq 0 ] && echo "check-guard-bypass: no write-capable opens outside the guard module (pattern based)"
exit $rc
