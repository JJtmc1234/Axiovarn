#!/bin/sh
# SPDX-License-Identifier: MIT
# Host test for the T034 IPI layer: ICR encoder bit layout, ax_lapic_ipi against a fake LAPIC
# (xAPIC buffer and x2APIC MSR log), ax_ipi_* registration and dispatch through the real irq.c.
# Host-tested only; says nothing about hardware. Builds under $AX_TMP.
cd "$(dirname "$0")/../../.." || exit 77
K=kernel
OUT=${AX_TMP:-$(mktemp -d "$HOME/.cache/axiovarn/ipi-host.XXXXXX")}
CC=${CC:-gcc}
export TMPDIR=$OUT
command -v "$CC" >/dev/null 2>&1 || { echo "no host compiler"; exit 77; }
"$CC" -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
	-DAX_HOST_TEST -I$K/include -I$K/arch/x86_64 -idirafter tests/host/stubs \
	-o "$OUT/ipi-host" tests/host/ipi/test_ipi.c $K/arch/x86_64/irq.c \
	$K/arch/x86_64/lapic.c $K/arch/x86_64/ipi.c || exit 1
"$OUT/ipi-host" || exit 1
