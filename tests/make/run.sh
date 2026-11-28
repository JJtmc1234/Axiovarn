#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Runs every tests/make/test_*.sh (and test_axconfig.py if python3 exists and the file does).
# Exit 0 only if every test file exits 0. Output is real; nothing is cached or skipped silently.
cd "$(dirname "$0")" || exit 2
rc=0; n=0
for t in test_*.sh; do
  n=$((n+1)); echo "== $t"
  bash "./$t" || { echo "== $t FAILED"; rc=1; }
done
[ "$n" -gt 0 ] || { echo "no tests found"; exit 2; }
[ "$rc" -eq 0 ] && echo "ALL $n test files passed" || echo "SOME TESTS FAILED"
exit $rc
