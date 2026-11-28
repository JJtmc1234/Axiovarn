#!/bin/sh
# SPDX-License-Identifier: MIT
# Mutation check of the fake bus model (MOCK): each mutant of fakebus.c must make the suite fail.
# Run from the repo root with a clean tests/host/pci/fakebus.c (it is restored with git checkout after each mutant).
cd "$(dirname "$0")/../../.." || exit 2
git diff --quiet tests/host/pci/fakebus.c || { echo "fakebus.c has uncommitted changes, commit first" >&2; exit 2; }
f=tests/host/pci/fakebus.c
i=0
while IFS= read -r m; do
  i=$((i+1))
  sed -i "$m" $f
  if git diff --quiet $f; then echo "m$i NOOP (sed did not match): $m"; continue; fi
  if ./tests/host/pci/run.sh test_fakebus test_fakebus_selfcheck >/dev/null 2>&1; then echo "m$i SURVIVED: $m"; else echo "m$i killed: $m"; fi
  git checkout -q $f
done <<'LIST'
s|^\t\twmask(d, off, 4, 0);|\t\t;|
s|put(d, off + 4, 4, 0); wmask(d, off + 4, 4, 0); }|put(d, off + 4, 4, 0); }|
s|(uint32_t)addr \& wlo|(uint32_t)addr|g
s|(uint32_t)(addr >> 32) \& whi|(uint32_t)(addr >> 32)|
s/if (!d || !(d->pcie || off < 256))/if (!d)/
s/(w != 1 \&\& w != 2 \&\& w != 4) || //
s/(toff \& ~7u) | (bir \& 7u)/(toff \& ~7u)/
s/(pba_off \& ~7u) | (pba_bir \& 7u)/(pba_off \& ~7u)/
s/d->cfg\[off + 4\] = bar;/;/
s/d->cfg\[off + 3\] = cfg_type;/;/
s/d->cfg\[off + 2\] = 16;/;/
s/put(d, off + 8, 4, offset);/;/
s/put(d, off + 12, 4, length);/;/
s/put(d, 0x2E, 2, sd);/;/
s/d->cfg\[R_IRQ + 1\] = pin;/;/
s/if (sec == 0 || cur < sec/if (cur < sec/
s/hi = (uint32_t)(m >> 32);/hi = 0xFFFFFFFFu;/
s/lo = (uint32_t)m \& 0xFFFFFFF0u,/lo = 0xFFFFFFF0u,/
s/put(d, 0x2C, 2, sv);/;/
s/put(d, off + 2, 2, is64 ? 0x0080 : 0);/;/
s/put(d, off + 2, 2, (uint32_t)(table_size - 1));/;/
LIST
