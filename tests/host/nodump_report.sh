#!/bin/sh
# SPDX-License-Identifier: MIT
# Report-only: which host-test directories neither link tests/common/ax_nodump.o nor carry their own
# constructor that calls prctl(PR_SET_DUMPABLE, 0)? Reads files, writes nothing, ALWAYS exits 0.
#   sh tests/host/nodump_report.sh
# A directory counts as covered if any of its .c/.h/.sh/Makefile files mentions PR_SET_DUMPABLE, ax_nodump or
# AX_NODUMP_OBJ, or includes one of the shared headers (nocore.h, axnodump.h, nodump.h). It is a text scan,
# not a proof: "covered" means the pattern is present, not that every binary in the directory links it.
cd "$(dirname "$0")/../.." || exit 0
pat='PR_SET_DUMPABLE|ax_nodump|AX_NODUMP_OBJ|nocore\.h|axnodump\.h|nodump\.h'
total=0; missing=0
# every directory that holds a run.sh (host tests, serial, kernel unit tests) plus tests/host itself (Makefile build)
dirs=$( { ls -d tests/host/*/run.sh tests/serial/run.sh kernel/*/tests/run*.sh 2>/dev/null; echo tests/host/Makefile; } | sed 's|/[^/]*$||' | sort -u )
for d in $dirs; do
  [ -d "$d" ] || continue
  total=$((total+1))
  if [ "$d" = tests/host ]; then files=$(ls "$d"/*.c "$d"/*.h "$d"/Makefile 2>/dev/null); else files=$(find "$d" -type f \( -name '*.c' -o -name '*.h' -o -name '*.sh' -o -name 'Makefile' \) 2>/dev/null); fi
  [ -n "$files" ] || continue
  # shellcheck disable=SC2086
  if grep -Eq "$pat" $files 2>/dev/null; then continue; fi
  # a directory whose scripts never compile or run C (no cc/gcc/clang/make/$CC) has nothing to link: not a gap
  hasc=0; for f in $files; do case $f in *.c) hasc=1;; esac; done
  # shellcheck disable=SC2086
  if [ "$hasc" = 0 ] && ! grep -Eq '(^|[^A-Za-z_])(cc|gcc|clang|make)[[:space:]]|\$\{?CC\b' $files 2>/dev/null; then
    echo "n/a     $d  (no C compile or make in its scripts)"; continue
  fi
  # the C files with a main() are the ones that need it
  # shellcheck disable=SC2086
  mains=$(grep -lE '^[[:space:]]*(int|void)[[:space:]]+main[[:space:]]*\(' $files 2>/dev/null | tr '\n' ' ')
  missing=$((missing+1))
  echo "MISSING $d  (no link of ax_nodump.o, no PR_SET_DUMPABLE constructor; C files with main: ${mains:-none})"
done
echo "nodump report: $missing of $total test directories lack a non-dumpable constructor (report only, exit 0)"
exit 0
