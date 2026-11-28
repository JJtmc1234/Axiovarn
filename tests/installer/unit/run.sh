#!/bin/sh
# SPDX-License-Identifier: MIT
# Host-only unit tests for the installer parsers. Never opens a real block device.
# A pass here is evidence level "host-tested". Fails if zero tests ran.
set -eu
cd "$(dirname "$0")"
mkdir -p "${AXIOVARN_SCRATCH:-$HOME/.cache/axiovarn/scratch}"
out=$(mktemp -p "${AXIOVARN_SCRATCH:-$HOME/.cache/axiovarn/scratch}" axv-unit.XXXXXX)
trap 'rm -f "$out"' EXIT
rc=0
python3 -I -B -m unittest discover -v -s . -p 'test_*.py' >"$out" 2>&1 || rc=$?
cat "$out"
n=$(sed -n 's/^Ran \([0-9][0-9]*\) test.*/\1/p' "$out" | tail -1)
if [ -z "$n" ] || [ "$n" -eq 0 ]; then
    echo "run.sh: FAIL, zero tests ran" >&2
    exit 1
fi
exit "$rc"
