#!/bin/sh
# SPDX-License-Identifier: MIT
# Discovered by tests/host/run-all.sh (contract: exit 0 pass, 77 skip, other fail; write only under $AX_TMP; cwd = repo root).
# S0 of the socket layer (T033, L10-W02): host tests of the gate, limits, lock wrapper, stopgap ABI and the host harness.
# HOST-MODEL. CC defaults to clang here (the run-all default); it also builds with CC=gcc (the kernel-mode check still uses clang).
cd "$(dirname "$0")/../../.." || exit 2
exec sh tests/host/net/build_and_run.sh .
