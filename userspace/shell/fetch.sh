#!/bin/sh
# SPDX-License-Identifier: MIT
# Fetch dash 0.5.12 into build/shell/dl and verify the pinned sha256. Network needed only here.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
BUILD=${BUILD:-$root/build}
dl=$BUILD/shell/dl
mkdir -p "$dl"
[ -f "$dl/dash-0.5.12.tar.gz" ] || curl -fsSL -o "$dl/dash-0.5.12.tar.gz" \
  http://gondor.apana.org.au/~herbert/dash/files/dash-0.5.12.tar.gz
(cd "$dl" && sha256sum -c "$here/SHA256SUMS")
