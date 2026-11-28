#!/bin/sh
# SPDX-License-Identifier: MIT
# Discovered by tests/host/run-all.sh (contract: exit 0 pass, 77 skip, other fail; write only under $AX_TMP).
# The real work is tests/host/sched/run-preempt.sh, shared logic stays in one place; its exit status is passed through.
cd "$(dirname "$0")/../../.." || exit 2
exec sh tests/host/sched/run-preempt.sh
