#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Delegates get ABSOLUTE paths (they may chdir) and run/debug always pass --headless.
# Owner: L02-W06. Uses lib.sh from L02-W07. Run: AX_ROOT=<tree with Makefile+make/> bash tests/make/test_delegate_paths.sh
. "$(dirname "$0")/lib.sh"; new_sandbox || { finish; exit 1; }

# mkiso creates a real ISO file; axv-test cd's away, then checks the paths still resolve.
cat > "$SB/scripts/mkiso.sh" <<'EOF'
#!/bin/sh
mkdir -p "$BUILD" && echo iso > "$ISO"
EOF
cat > "$SB/tests/boot/axv-test" <<'EOF'
#!/bin/sh
cd / || exit 90
for v in AXV_ISO AXV_BUILD AXV_CONFIG ISO KERNEL BUILD; do
  eval "p=\$$v"
  case "$p" in /*) ;; *) echo "$v not absolute: $p" >&2; exit 91;; esac
done
[ -f "$AXV_ISO" ]    || { echo "AXV_ISO not a regular file: $AXV_ISO" >&2; exit 92; }
[ -d "$AXV_BUILD" ]  || { echo "AXV_BUILD not a dir: $AXV_BUILD" >&2; exit 93; }
[ -f "$AXV_CONFIG" ] || { echo "AXV_CONFIG not a file: $AXV_CONFIG" >&2; exit 94; }
exit 0
EOF
chmod +x "$SB/scripts/mkiso.sh" "$SB/tests/boot/axv-test"

mk test
assert_rc_zero "make test: delegate that chdirs still resolves AXV_ISO/AXV_BUILD/AXV_CONFIG" $RC
mk_env -- test BUILD=out
assert_rc_zero "make test BUILD=out: still resolves after chdir" $RC
assert_eq "BUILD=out: test ISO landed under out/test/" "yes" "$([ -f "$SB/out/test/axiovarn.iso" ] && echo yes || echo no)"

# (Spaces in BUILD/ISO are not supported: GNU make splits them in prerequisite lists.)

# run/debug: absolute --iso and always --headless
for tgt in run debug; do
  : > "$LOG"; mk $tgt
  line=$(grep '^run-qemu ' "$LOG" | head -1)
  assert_contains "make $tgt passes --headless" "$line" "--headless"
  assert_contains "make $tgt passes an absolute --iso" "$line" "--iso $SB/build/axiovarn.iso"
done
: > "$LOG"; mk debug; line=$(grep '^run-qemu ' "$LOG" | head -1)
assert_contains "make debug passes --debug" "$line" "--debug"
: > "$LOG"; mk run HEADLESS=; line=$(grep '^run-qemu ' "$LOG" | head -1)
assert_contains "no option turns --headless off (HEADLESS= ignored)" "$line" "--headless"
# 124 (run-qemu.sh timeout) is a failure, never success
mk_env STUB_RC_run_qemu=124 -- run
assert_rc_nonzero "make run does not map 124 (timeout) to success" $RC
assert_contains "make run reports status 124" "$OUT" "exited with status 124"
finish
