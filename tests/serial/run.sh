#!/bin/sh
set -e
cd "$(dirname "$0")/../.."
out=${TMPDIR:-/tmp}/serial_host_test
${CC:-cc} -Wall -Wextra -DAX_SERIAL_HOST_TEST -Ikernel/include \
  tests/serial/host_test.c kernel/arch/x86_64/serial.c -o "$out"
"$out"
