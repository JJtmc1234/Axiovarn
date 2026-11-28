#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# tests/aarch64/identity.sh: prove that a change leaves the DEFAULT x86-64 build unchanged.
# Owner: L14-W09 (T041). Host-only: builds and hashes; QEMU is used only with --run-test (make test).
#
# Method: ONE throwaway `git clone --local --no-hardlinks` under a mktemp -d in ~/.cache/axiovarn
# (never a live worktree). BASE and HEAD are checked out in turn in that one clone, so the source
# directory is the same both times (the kernel embeds it through -g). For each revision it does
# `make clean; make defconfig; make iso; make test-iso` and records:
#   - sha256 of build/kernel.elf and build/test/kernel.elf (must be IDENTICAL)
#   - per-file extent sha256 of build/axiovarn.iso and build/test/axiovarn.iso, read out of the ISO
#     (the raw ISO is not bit-reproducible: timestamps/GUIDs in metadata sectors; reported, not judged)
#   - sha256 of .config, build/config.mk, build/generated/ax/autoconf.h
#   - `make -n` output on a clean tree (default, boot-test, and with a CFLAGS variable): must be IDENTICAL
# Exit: 0 identical, 1 difference found, 2 usage/setup error, 3 mutation survived.
#
# Usage: identity.sh [--base REV] [--head REV] [--probe] [--mutate] [--run-test] [--keep]
#   --probe     also build HEAD with an empty kernel/arch/aarch64/probe.c added; kernel.elf must equal HEAD's
#   --mutate    negative control: change -O2 to -Os in the clone's kernel/Makefile.inc, rebuild, and
#               require the comparison to FAIL (exit 0 means "mutation caught"; 3 means the checker is blind)
#   --run-test  after the comparison run `make defconfig && make test` on HEAD in the clone and report rc
#   --keep      do not delete the scratch dir (printed)
# Defaults: BASE = main, HEAD = the current HEAD of the repo this script is in.
set -u
ROOT=${AX_REPO:-$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)}
BASE=main HEADREV=HEAD PROBE=0 MUTATE=0 RUNTEST=0 KEEP=0
while [ $# -gt 0 ]; do
  case $1 in
    --base) BASE=${2:?}; shift 2;;
    --head) HEADREV=${2:?}; shift 2;;
    --probe) PROBE=1; shift;;
    --mutate) MUTATE=1; shift;;
    --run-test) RUNTEST=1; shift;;
    --keep) KEEP=1; shift;;
    -h|--help) sed -n '2,25p' "$0"; exit 0;;
    *) echo "identity: unknown argument: $1" >&2; exit 2;;
  esac
done
die() { echo "identity: $1" >&2; exit 2; }
for t in git make clang ld.lld xorriso python3 sha256sum; do command -v "$t" >/dev/null || die "missing tool: $t"; done
BASE_SHA=$(git -C "$ROOT" rev-parse --verify "$BASE^{commit}") || die "cannot resolve $BASE"
HEAD_SHA=$(git -C "$ROOT" rev-parse --verify "$HEADREV^{commit}") || die "cannot resolve $HEADREV"

PARENT=${AX_CACHE:-$HOME/.cache/axiovarn}
mkdir -p "$PARENT" || die "cannot create $PARENT"
T=$(mktemp -d "$PARENT/identity.XXXXXX") || die "mktemp -d failed"
: > "$T/.identity-mine"
cleanup() {
  if [ "$KEEP" = 1 ]; then echo "identity: kept $T"; return; fi
  case $T in "$PARENT"/identity.*) [ -f "$T/.identity-mine" ] && rm -rf -- "$T";; esac
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
C=$T/src OUT=$T/out
mkdir -p "$OUT"
git clone -q --local --no-hardlinks "$ROOT" "$C" || die "clone failed"

# extent hashes of every regular file in an ISO: "<path> <size> <sha256>" sorted
cat > "$T/isohash.py" <<'PY'
import hashlib, re, subprocess, sys
iso = sys.argv[1]
out = subprocess.run(["xorriso", "-indev", iso, "-find", "/", "-type", "f", "-exec", "report_lba"],
                     capture_output=True, text=True).stdout
rows = []
with open(iso, "rb") as f:
    for line in out.splitlines():
        m = re.match(r"File data lba:\s*\d+\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*,\s*'(.*)'", line)
        if not m:
            continue
        lba, blocks, size, path = int(m[1]), int(m[2]), int(m[3]), m[4]
        f.seek(lba * 2048)
        rows.append("%s %d %s" % (path, size, hashlib.sha256(f.read(size)).hexdigest()))
if not rows:
    sys.exit("no files found in " + iso)
print("\n".join(sorted(rows)))
PY

# measure LABEL: build the checked-out tree in $C and record everything under $OUT/LABEL
measure() {
  local d=$OUT/$1; mkdir -p "$d"
  ( cd "$C" || exit 1
    make clean >/dev/null 2>&1 || exit 1
    make defconfig >/dev/null 2>&1 || exit 1
    make -n all > "$d/mk-n-default.txt" 2>&1
    make -n all CFLAGS=-DAX_IDENTITY_CFLAGS=1 > "$d/mk-n-cflags.txt" 2>&1
    make -n all BUILD=build/test KERNEL=build/test/kernel.elf CFLAGS=-DAX_BOOT_TEST=1 > "$d/mk-n-test.txt" 2>&1
    make iso > "$d/build.log" 2>&1 || { echo "identity: make iso failed ($1), see $d/build.log" >&2; tail -5 "$d/build.log" >&2; exit 1; }
    make test-iso >> "$d/build.log" 2>&1 || { echo "identity: make test-iso failed ($1)" >&2; tail -5 "$d/build.log" >&2; exit 1; }
    sha256sum build/kernel.elf build/test/kernel.elf .config build/config.mk build/generated/ax/autoconf.h > "$d/files.sha"
    python3 -I "$T/isohash.py" build/axiovarn.iso > "$d/iso-files.txt" || exit 1
    python3 -I "$T/isohash.py" build/test/axiovarn.iso > "$d/test-iso-files.txt" || exit 1
    sha256sum build/axiovarn.iso build/test/axiovarn.iso > "$d/iso-raw.sha"
  ) || return 1
}
checkout() { git -C "$C" checkout -q --detach -f "$1" && git -C "$C" clean -qfdx -e build -e .config >/dev/null 2>&1; }

fail=0
cmp_item() {  # cmp_item NAME FILE_A FILE_B
  if cmp -s "$2" "$3"; then echo "PASS  $1 identical"; else echo "FAIL  $1 differs"; diff "$2" "$3" | head -8 | sed 's/^/        /'; fail=1; fi
}
compare() {   # compare LABEL_A LABEL_B
  local a=$OUT/$1 b=$OUT/$2
  echo "== $1 vs $2"
  cmp_item "kernel.elf sha256 (default build)"   <(sed -n 1p "$a/files.sha") <(sed -n 1p "$b/files.sha")
  cmp_item "kernel.elf sha256 (AX_BOOT_TEST build/test)" <(sed -n 2p "$a/files.sha") <(sed -n 2p "$b/files.sha")
  echo "INFO  $1 kernel.elf $(sed -n 1p "$a/files.sha" | cut -c1-64); build/test/kernel.elf $(sed -n 2p "$a/files.sha" | cut -c1-64)"
  echo "INFO  $2 kernel.elf $(sed -n 1p "$b/files.sha" | cut -c1-64); build/test/kernel.elf $(sed -n 2p "$b/files.sha" | cut -c1-64)"
  cmp_item ".config, config.mk, autoconf.h sha256" <(sed -n '3,5p' "$a/files.sha") <(sed -n '3,5p' "$b/files.sha")
  cmp_item "ISO per-file extent hashes (default)" "$a/iso-files.txt" "$b/iso-files.txt"
  cmp_item "ISO per-file extent hashes (build/test)" "$a/test-iso-files.txt" "$b/test-iso-files.txt"
  cmp_item "make -n all (default)" "$a/mk-n-default.txt" "$b/mk-n-default.txt"
  cmp_item "make -n all CFLAGS=-D..." "$a/mk-n-cflags.txt" "$b/mk-n-cflags.txt"
  cmp_item "make -n all (boot-test build)" "$a/mk-n-test.txt" "$b/mk-n-test.txt"
  if cmp -s <(cut -d' ' -f1 "$a/iso-raw.sha") <(cut -d' ' -f1 "$b/iso-raw.sha"); then echo "INFO  raw ISO sha256 identical"
  else echo "INFO  raw ISO sha256 differs (expected: ISO metadata is not reproducible; files judged above)"; fi
}

echo "identity: base=$BASE_SHA head=$HEAD_SHA scratch=$T"
checkout "$BASE_SHA" && measure base || die "measuring BASE failed"
checkout "$HEAD_SHA" && measure head || die "measuring HEAD failed"
compare base head
main_fail=$fail

if [ "$PROBE" = 1 ]; then
  checkout "$HEAD_SHA"; mkdir -p "$C/kernel/arch/aarch64"; : > "$C/kernel/arch/aarch64/probe.c"
  measure probe || die "measuring PROBE failed"
  compare head probe
  main_fail=$fail
  rm -f -- "$C/kernel/arch/aarch64/probe.c"; rmdir "$C/kernel/arch/aarch64" 2>/dev/null
fi

if [ "$MUTATE" = 1 ]; then
  checkout "$HEAD_SHA"
  sed -i 's/-O2 -g -MMD/-Os -g -MMD/' "$C/kernel/Makefile.inc"
  if git -C "$C" diff --quiet -- kernel/Makefile.inc; then die "mutation NOT APPLIED (sed matched nothing)"; fi
  measure mutant || die "measuring MUTANT failed"
  fail=0; compare head mutant > "$T/mutant.out"; cat "$T/mutant.out"
  if [ "$fail" = 1 ]; then echo "MUTATION CAUGHT: the checker reports a difference for -O2 -> -Os"; fail=$main_fail
  else echo "MUTATION SURVIVED: the checker did not notice -O2 -> -Os"; exit 3; fi
fi

if [ "$RUNTEST" = 1 ]; then
  checkout "$HEAD_SHA"
  ( cd "$C" && make clean >/dev/null 2>&1; make defconfig >/dev/null 2>&1 && make test > "$OUT/make-test.log" 2>&1 ); rc=$?
  echo "== make defconfig && make test on HEAD (QEMU, x86-64): rc=$rc"; tail -6 "$OUT/make-test.log" | sed 's/^/    /'
  [ "$rc" = 0 ] || fail=1
fi
if [ "$main_fail" = 1 ] || [ "$fail" = 1 ]; then echo "identity: FAIL"; exit 1; fi
echo "identity: PASS"
