#!/bin/sh
# SPDX-License-Identifier: MIT
# Usage: dma-markers.sh LOG SUITE...   exit 0 if every SUITE has both an AXV-TEST BEGIN and END line in LOG
# (CRLF tolerant), else print an AXV-TEST FAIL line and exit 1. Used by tests/qemu/dma.sh.
log=$1; shift
for su in "$@"; do
  grep -aqE "AXV-TEST BEGIN $su[[:space:]]*$" "$log" && grep -aqE "AXV-TEST END $su " "$log" \
    || { echo "AXV-TEST FAIL $su.missing-markers (BEGIN/END for suite $su not in $log)"; exit 1; }
done
