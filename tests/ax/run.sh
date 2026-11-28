#!/bin/sh
# SPDX-License-Identifier: MIT
# Run the ax host tests. Usage: tests/ax/run.sh [-v]
# No bytecode is written (-B, and the env var for child interpreters).
cd "$(dirname "$0")" || exit 1
PYTHONDONTWRITEBYTECODE=1
export PYTHONDONTWRITEBYTECODE
exec python3 -I -B -m unittest discover -s . -p 'test_*.py' "$@"
