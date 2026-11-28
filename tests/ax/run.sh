#!/bin/sh
# SPDX-License-Identifier: MIT
# Run the ax host tests. Usage: tests/ax/run.sh [-v]
cd "$(dirname "$0")" || exit 1
exec python3 -I -m unittest discover -s . -p 'test_*.py' "$@"
