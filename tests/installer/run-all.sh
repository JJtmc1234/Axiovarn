#!/bin/sh
# SPDX-License-Identifier: MIT
# Run every installer host test suite in one go, from anywhere (it finds the repo root itself).
#   tests/installer/run-all.sh [--allow-skip] [--with-qemu] [--only NAME[,NAME...]]
# Suites: static unit adversarial multiboot bootloader recovery (W12 ptbackup) vectors guard-c (W08 C tests)
# and the stage 1 image suites (T038): mkimage (own dir); imgguard, espdeploy, verifyimage and layout tests run inside the unit suite. A missing suite dir counts as SKIPPED.
# run-qemu-tests.sh (W09) boots QEMU and takes minutes, so it runs only with --with-qemu.
# Evidence level of a pass without --with-qemu: host-tested. Nothing then runs QEMU or opens a real device.
# With --with-qemu its exit code decides too, and its lines are labelled QEMU or HOST-ONLY by itself.
# Exit 0 only if every suite ran, none failed, none ran zero tests, and nothing was skipped
# (unless --allow-skip). Tools are taken from tools/installer in this tree. To test sibling
# worktrees before merging, export AXIOVARN_INSTALLER_TOOLS=<dir>:<dir>... (searched first).
set -u
ALLOW_SKIP=0
WITH_QEMU=0
ONLY=""
while [ $# -gt 0 ]; do
    case "$1" in
        --allow-skip) ALLOW_SKIP=1 ;;
        --with-qemu) WITH_QEMU=1 ;;
        --only) shift; ONLY="${1:-}" ;;
        -h|--help) sed -n 2,11p "$0"; exit 0 ;;
        *) echo "run-all.sh: unknown argument $1" >&2; exit 2 ;;
    esac
    shift
done

HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
TIN="$ROOT/tests/installer"
export AXIOVARN_REPO_ROOT="$ROOT"
export PYTHONDONTWRITEBYTECODE=1
export PYTHONPATH="$ROOT/tools/installer${PYTHONPATH:+:$PYTHONPATH}"

# W11's adversarial suite locates components through these variables (defaults are sibling
# worktrees). Point them at this tree unless the caller already chose.
TI="$ROOT/tools/installer"
export W02_DIR="${W02_DIR:-$TI}" W04_DIR="${W04_DIR:-$TI}" W05_DIR="${W05_DIR:-$TI}"
export W08_DIR="${W08_DIR:-$TI/wguard}" DRIVER_DIR="${DRIVER_DIR:-$TI}"
[ "$ALLOW_SKIP" -eq 1 ] && export ALLOW_SKIP=1

# No core dumps on Mother: disable them for everything we start, and check afterwards.
ulimit -c 0 2>/dev/null
export ASAN_OPTIONS="${ASAN_OPTIONS:-disable_coredump=1:abort_on_error=0}"
START_TS=$(date '+%Y-%m-%d %H:%M:%S')

BASE="${AXIOVARN_SCRATCH:-$HOME/.cache/axiovarn/scratch}"
mkdir -p "$BASE" || exit 2
SCR=$(mktemp -d -p "$BASE" runall.XXXXXX) || exit 2
trap 'rm -rf "$SCR"' EXIT INT TERM
export TMPDIR="$SCR"

# 1. Gate: static scan for raw device access. Refuse to run anything else if it fails.
echo "== gate: static raw-device scan (INV-19a)"
if ! python3 -B -m unittest discover -s "$TIN/static" -p 'test_no_raw_open.py' >"$SCR/gate.log" 2>&1; then
    cat "$SCR/gate.log"
    echo "run-all.sh: REFUSING TO RUN, static scan found raw device access or failed" >&2
    exit 3
fi
tail -n 3 "$SCR/gate.log"

TOTAL_RAN=0; TOTAL_FAIL=0; TOTAL_SKIP=0; BAD=0
SUMMARY=""

record() { # name ran failed skipped note
    SUMMARY="$SUMMARY$(printf '%-12s ran=%-4s failed=%-3s skipped=%-3s %s' "$1" "$2" "$3" "$4" "$5")
"
    TOTAL_RAN=$((TOTAL_RAN + $2)); TOTAL_FAIL=$((TOTAL_FAIL + $3)); TOTAL_SKIP=$((TOTAL_SKIP + $4))
}

# run_suite NAME DIR MODULE...   (modules are bare names without .py; empty list = discover test_*.py)
run_suite() {
    name=$1; dir=$2; shift 2
    case ",$ONLY," in ,,) ;; *",$name,"*) ;; *) return ;; esac
    echo "== suite: $name ($dir)"
    if [ ! -d "$dir" ]; then
        echo "   directory missing"
        record "$name" 0 0 1 "SKIPPED: directory missing"
        return
    fi
    if [ $# -eq 0 ]; then
        set -- $(cd "$dir" && ls test_*.py 2>/dev/null | sed 's/\.py$//')
    fi
    if [ $# -eq 0 ]; then
        record "$name" 0 0 1 "SKIPPED: no test files"
        return
    fi
    log="$SCR/$name.log"
    ( cd "$dir" && python3 -B -W ignore -m unittest -v "$@" ) >"$log" 2>&1
    rc=$?
    cat "$log"
    ran=$(sed -n 's/^Ran \([0-9][0-9]*\) test.*/\1/p' "$log" | tail -1)
    ran=${ran:-0}
    st=$(grep -E '^(OK|FAILED)' "$log" | tail -n 1)
    failed=0; skipped=0
    f=$(echo "$st" | sed -n 's/.*failures=\([0-9]*\).*/\1/p' | tail -1); [ -n "$f" ] && failed=$((failed + f))
    e=$(echo "$st" | sed -n 's/.*errors=\([0-9]*\).*/\1/p' | tail -1); [ -n "$e" ] && failed=$((failed + e))
    s=$(echo "$st" | sed -n 's/.*skipped=\([0-9]*\).*/\1/p' | tail -1); [ -n "$s" ] && skipped=$s
    note=""
    if [ "$rc" -ne 0 ] && [ "$failed" -eq 0 ]; then failed=1; note="nonzero exit $rc"; fi
    if [ "$ran" -eq 0 ]; then failed=$((failed + 1)); note="ZERO TESTS RAN"; fi
    record "$name" "$ran" "$failed" "$skipped" "$note"
}


# guard-c: W08's C tests, built here with ASan/UBSan, never dumpable, scratch under $SCR.
run_guard_c() {
    name=guard-c
    case ",$ONLY," in ,,) ;; *",$name,"*) ;; *) return ;; esac
    dir="$TIN/wguard"
    echo "== suite: $name ($dir)"
    if [ ! -d "$dir" ] || ! ls "$dir"/test_*.c >/dev/null 2>&1; then
        record "$name" 0 0 1 "SKIPPED: no C tests in $dir"; return
    fi
    CC=$(command -v cc || command -v gcc)
    if [ -z "$CC" ]; then record "$name" 0 1 0 "no C compiler"; return; fi
    NODUMP_C="$TIN/unit/nodump.c"   # constructor: prctl(PR_SET_DUMPABLE,0) before main, in the binary itself
    ran=0; failed=0; note=""
    for src in "$dir"/test_*.c; do
        t=$(basename "$src" .c)
        if ! "$CC" -Wall -Wextra -Werror=implicit-function-declaration -Werror=incompatible-pointer-types -Werror=int-conversion -O1 -g -fsanitize=address,undefined -I "$ROOT/tools/installer/wguard" \
                -o "$SCR/$t" "$ROOT/tools/installer/wguard/wguard.c" "$src" "$NODUMP_C" >"$SCR/$t.build" 2>&1; then
            cat "$SCR/$t.build"; failed=$((failed + 1)); note="$note build-failed:$t"; continue
        fi
        args=""
        case "$t" in *vectors*) args="$TIN/vectors/protected-list.json" ;; esac
        opts="disable_coredump=1:abort_on_error=0"
        # W08's vector reader leaks its own JSON tree (harness, not the guard): leak checking is
        # off for that one binary only. The guard's own test keeps leak checking on.
        case "$t" in *vectors*) opts="$opts:detect_leaks=0"; note="$note (leak check off for $t: harness leak)" ;; esac
        ( cd "$SCR" && ASAN_OPTIONS="$opts" UBSAN_OPTIONS="abort_on_error=0" TMPDIR="$SCR" "./$t" $args ) >"$SCR/$t.log" 2>&1
        rc=$?
        cat "$SCR/$t.log"
        n=$(grep -c '^ok' "$SCR/$t.log")
        if [ "$n" -eq 0 ]; then n=$(sed -n 's/^PASSED: \([0-9][0-9]*\) .*/\1/p' "$SCR/$t.log" | tail -1); n=${n:-0}; fi
        fl=$(grep -cE '^(FAIL|not ok)' "$SCR/$t.log")
        ran=$((ran + n)); failed=$((failed + fl))
        if [ "$rc" -ne 0 ] && [ "$fl" -eq 0 ]; then failed=$((failed + 1)); note="$note nonzero-exit:$t"; fi
        if [ "$n" -eq 0 ]; then failed=$((failed + 1)); note="$note ZERO-CHECKS:$t"; fi
    done
    record "$name" "$ran" "$failed" 0 "$note"
}

UNIT_MODS=$(cd "$TIN/unit" 2>/dev/null && ls test_*.py 2>/dev/null | sed 's/\.py$//' | rg -v '^test_ptbackup$' | tr '\n' ' ')
# shellcheck disable=SC2086
run_suite static      "$TIN/static"
# shellcheck disable=SC2086
run_suite unit        "$TIN/unit" $UNIT_MODS
run_suite adversarial "$TIN/adversarial"
run_suite multiboot   "$TIN/multiboot"
run_suite bootloader  "$TIN/bootloader"
run_suite recovery    "$TIN/unit" test_ptbackup
run_suite vectors     "$TIN/vectors"
# Stage 1 image suites (T038). The mkimage suite has its own directory (W01).
run_suite mkimage     "$TIN/mkimage"
# imgguard, espdeploy, verifyimage, rootfs placeholder and layout tests live in tests/installer/unit and run in the unit suite.
run_guard_c

QEMU_NOTE="no QEMU"
if [ "$WITH_QEMU" -eq 1 ]; then
    echo "== run-qemu-tests.sh (real QEMU, may take minutes)"
    "$TIN/run-qemu-tests.sh"; qrc=$?
    if [ "$qrc" -ne 0 ]; then TOTAL_FAIL=$((TOTAL_FAIL + 1)); QEMU_NOTE="QEMU stage FAILED rc=$qrc"; else QEMU_NOTE="QEMU stage passed"; fi
else
    echo "== not run: run-qemu-tests.sh (pass --with-qemu)"
fi

# Core dump check (Archie rule). Fails only for entries that are ours: the exe is under our scratch dir
# or is one of the tools this script runs. Other sessions' dumps are listed, not attributed to this run.
if command -v coredumpctl >/dev/null 2>&1; then
    ALLD=$(coredumpctl list --no-pager --since "$START_TS" 2>/dev/null | grep -vE '^(No coredumps|TIME)' | grep . || true)
    OURS=$(printf '%s\n' "$ALLD" | grep -E "$SCR|/axiovarn/scratch/(runall|axv-unit)|qemu|limine|mkfakedisk|mkimage|wg_indep" | grep . || true)
    OTHERS=$(printf '%s\n' "$ALLD" | grep -c . || true)
    SCRATCH_HITS=$(printf '%s\n' "$ALLD" | grep -E "$HOME/.cache/axiovarn/scratch|qemu|limine|mcopy|mformat|sgdisk|mkimage|mkfakedisk|wg_indep" | grep . || true)
    echo "coredumps: $OTHERS entries since $START_TS in total, $(printf '%s\n' "$OURS" | grep -c . || true) attributed to this run"
    [ -n "$ALLD" ] && { echo "coredumps: all entries (other sessions' ones are not failures here):"; printf '%s\n' "$ALLD" | cut -c1-200 | sed 's/^/    /'; }
    if [ -n "$SCRATCH_HITS" ]; then
        echo "WARN: core dump entries whose exe is under ~/.cache/axiovarn/scratch or matches our tool names (check whose they are):" >&2
        printf '%s\n' "$SCRATCH_HITS" | cut -c1-200 | sed 's/^/    /' >&2
    fi
    if [ -n "$OURS" ]; then
        echo "run-all.sh: FAIL, core dump(s) of ours since $START_TS:" >&2; printf '%s\n' "$OURS" >&2
        TOTAL_FAIL=$((TOTAL_FAIL + 1))
    fi
else
    echo "coredumps: coredumpctl not available, not checked" >&2
fi

echo
echo "== per-suite totals"
printf '%s' "$SUMMARY"
echo "TOTAL        ran=$TOTAL_RAN failed=$TOTAL_FAIL skipped=$TOTAL_SKIP  (host-tested; $QEMU_NOTE)"
if [ "$TOTAL_FAIL" -gt 0 ]; then
    echo "run-all.sh: FAIL ($TOTAL_FAIL failing)"; exit 1
fi
if [ "$TOTAL_SKIP" -gt 0 ] && [ "$ALLOW_SKIP" -eq 0 ]; then
    echo "run-all.sh: FAIL ($TOTAL_SKIP skipped; pass --allow-skip to accept)"; exit 4
fi
[ "$TOTAL_RAN" -gt 0 ] || { echo "run-all.sh: FAIL (zero tests)"; exit 1; }
echo "run-all.sh: PASS"
