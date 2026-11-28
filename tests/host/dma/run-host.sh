#!/bin/sh
# SPDX-License-Identifier: MIT
# Self-test of the DMA host test infrastructure (fake PMM + stub headers).
# Usage: sh tests/host/dma/run-host.sh  (from repo root). Scratch: private mktemp dir under ~/.cache/axiovarn/t023 (override AX_CACHE), removed on exit.
# Other DMA tests reuse this directory: compile fake_phys.c with -Ikernel/include.
set -e
base=${AX_CACHE:-$HOME/.cache/axiovarn/t023}; mkdir -p "$base"; out=$(mktemp -d -p "$base" host.XXXXXX); trap 'rm -rf "$out"' EXIT
cc -std=gnu11 -Wall -Wextra -Werror -O1 -g -DAX_HOST_TEST -Ikernel/include -Itests/host/dma \
   tests/host/dma/fake_phys.c tests/host/dma/test_fake_phys.c -o "$out/test_fake_phys" -fno-pie -no-pie
echo "AXV-TEST BEGIN dma-fake"
"$out/test_fake_phys"

# addr.c (W03) smoke check against the fake. ADDR_C and EXTRA_INC can override for branches that
# are not merged yet; otherwise it runs only if kernel/mm/addr.c and ax/dma.h exist.
addr=${ADDR_C:-kernel/mm/addr.c}
if [ -f "$addr" ] && { [ -f kernel/include/ax/dma.h ] || [ -n "$EXTRA_INC" ]; }; then
	cc -std=gnu11 -Wall -Wextra -Werror -O1 -g -DAX_HOST_TEST -Ikernel/include \
	   ${EXTRA_INC:+-I$EXTRA_INC} -Itests/host/dma tests/host/dma/fake_phys.c tests/host/dma/smoke_addr.c "$addr" \
	   -o "$out/smoke_addr" -fno-pie -no-pie
	echo "AXV-TEST BEGIN dma-addr-smoke"
	"$out/smoke_addr"
else
	echo "AXV-TEST SKIP dma-addr-smoke (kernel/mm/addr.c or ax/dma.h not on this branch)"
fi
