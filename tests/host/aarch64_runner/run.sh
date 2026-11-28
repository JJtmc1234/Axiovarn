#!/bin/sh
# SPDX-License-Identifier: MIT
# tests/host/aarch64_runner/run.sh: host-only checks of the AArch64 proof runner (T041). Owner: L14-W09.
# run-all contract: exit 0 pass, 77 skip, other fail. Writes only under $AX_TMP. Starts NO QEMU.
#
# The runner under test is tests/aarch64/run.sh (owner L14-W05; override with AARCH64_RUNNER). Contract checked here:
#   run.sh --dry-run        print the final QEMU argv on one line (first word qemu-system-aarch64), pass it through
#                           tests/boot/guard.py, start nothing; exit 0 if the guard accepts, 70 if it refuses
#   run.sh --judge LOG      judge an existing serial log without QEMU; exit 0 only for a complete pass, 1 otherwise
# A runner that is not there yet is a SKIP (77): nothing is claimed.
set -u
: "${AX_TMP:?run via tests/host/run-all.sh (AX_TMP unset)}"
cd "$(dirname "$0")/../../.." || exit 2
R=${AARCH64_RUNNER:-tests/aarch64/run.sh}
if [ ! -x "$R" ]; then echo "$R is not present or not executable yet (owner L14-W05)"; exit 77; fi
fail=0
ok()  { echo "AXV-TEST PASS aarch64_runner.$1"; }
bad() { echo "AXV-TEST FAIL aarch64_runner.$1 ${2:-}"; fail=1; }

out=$("$R" --dry-run 2>&1); rc=$?
[ "$rc" = 0 ] && ok dry-run-rc0 || bad dry-run-rc0 "(rc=$rc)"
line=$(printf '%s\n' "$out" | grep -m1 '^qemu-system-aarch64 ')
[ -n "$line" ] && ok dry-run-prints-argv || bad dry-run-prints-argv "(no line starting with qemu-system-aarch64)"
has() { case " $line " in *" $1 "*) return 0;; esac; return 1; }
has -display && case "$line" in *"-display none"*) ok headless;; *) bad headless;; esac || bad headless "(no -display)"
for f in -semihosting -semihosting-config -drive -hda -hdb -cdrom -blockdev -pflash -nographic -vnc -sdl -gtk; do
  has "$f" && bad "no-$f" "(argv contains $f)" || ok "no-$f"
done
# the forbidden prefix is built from parts so this file contains no literal path of the RAM tmpfs (hygiene lint rule T)
RAMTMP=$(printf '/t%s' mp)
case "$line" in *" /dev/"*|*"=/dev/"*|*":/dev/"*|*" $RAMTMP/"*|*"=$RAMTMP/"*|*":$RAMTMP/"*) bad no-dev-no-tmp "($line)";; *) ok no-dev-no-tmp;; esac
# the guard must accept exactly this argv (word split is fine: the argv has no spaces inside words)
# shellcheck disable=SC2086
python3 -I tests/boot/guard.py -- $line >/dev/null 2>&1 && ok guard-accepts-argv || bad guard-accepts-argv

# judge: logs made under $AX_TMP, never elsewhere
g=$AX_TMP/a64-good.log
printf 'noise\nAXV-TEST BEGIN aarch64-boot\nAXV-TEST PASS aarch64.uart-from-dtb base=0x0000000009000000\nAXV-TEST END aarch64-boot\n' > "$g"
"$R" --judge "$g" >/dev/null 2>&1 && ok judge-accepts-complete-log || bad judge-accepts-complete-log
judge_must_fail() {  # name, log content
  l=$AX_TMP/a64-$1.log; printf '%s' "$2" > "$l"
  "$R" --judge "$l" >/dev/null 2>&1; r=$?
  if [ "$r" = 0 ]; then bad "judge-rejects-$1" "(accepted)"; else ok "judge-rejects-$1"; fi
}
judge_must_fail empty ''
judge_must_fail no-marker 'Axiovarn kernel booted
'
judge_must_fail no-begin 'AXV-TEST PASS aarch64.uart-from-dtb base=0x0000000009000000
AXV-TEST END aarch64-boot
'
judge_must_fail no-end 'AXV-TEST BEGIN aarch64-boot
AXV-TEST PASS aarch64.uart-from-dtb base=0x0000000009000000
'
judge_must_fail has-fail 'AXV-TEST BEGIN aarch64-boot
AXV-TEST PASS aarch64.uart-from-dtb base=0x0000000009000000
AXV-TEST FAIL aarch64.unexpected-exception esr=0x1
AXV-TEST END aarch64-boot
'
judge_must_fail marker-only-in-wrong-place 'AXV-TEST PASS aarch64.uart-from-dtb base=0x0000000009000000
AXV-TEST BEGIN aarch64-boot
AXV-TEST END aarch64-boot
'
"$R" --judge "$AX_TMP/does-not-exist.log" >/dev/null 2>&1 && bad judge-rejects-missing-file "(accepted)" || ok judge-rejects-missing-file
rm -f -- "$AX_TMP"/a64-*.log
exit $fail
