#!/bin/sh
# SPDX-License-Identifier: MIT
# Regression tests for scripts/check-tools.sh. Owner: L02-W09.
# Uses only fake programs and files under a temp dir. Writes nothing else.
# Exit 0 only if every case passes.
here=$(cd "$(dirname "$0")" && pwd)
ct=$here/../../scripts/check-tools.sh
t=$(mktemp -d) || exit 2
trap 'rm -rf "$t"' EXIT
pass=0; fail=0

# expect NAME WANT_RC PATTERN -- command...
expect() {
    name=$1; want=$2; pat=$3; shift 4
    out=$("$@" 2>&1); rc=$?
    if [ "$rc" -eq "$want" ] && { [ -z "$pat" ] || printf '%s\n' "$out" | grep -q -- "$pat"; }; then
        pass=$((pass+1)); echo "pass  $name"
    else
        fail=$((fail+1)); echo "FAIL  $name (rc=$rc want=$want pattern=$pat)"; printf '%s\n' "$out" | sed 's/^/      /'
    fi
}

fake() { printf '#!/bin/sh\necho "%s"\n' "$2" > "$t/$1"; chmod +x "$t/$1"; }

echo "baseline (needs the real toolchain on this host)"
expect baseline 0 'all required tools present' -- "$ct"

echo "finding 1: directories and empty files are not firmware"
mkdir "$t/dir"; : > "$t/empty"
expect ovmf-directory 1 'OVMF CODE' -- env OVMF_CODE="$t/dir" "$ct" -q
expect ovmf-empty-file 1 'OVMF CODE' -- env OVMF_CODE="$t/empty" "$ct" -q
mkdir "$t/lim"; for f in limine-bios.sys limine-bios-cd.bin limine-uefi-cd.bin BOOTX64.EFI; do echo x > "$t/lim/$f"; done
expect limine-complete 0 '' -- env LIMINE_DIR="$t/lim" "$ct" -q
: > "$t/lim/BOOTX64.EFI"
expect limine-empty-file 1 'BOOTX64.EFI' -- env LIMINE_DIR="$t/lim" "$ct" -q
rm "$t/lim/BOOTX64.EFI"; mkdir "$t/lim/BOOTX64.EFI"
expect limine-file-is-dir 1 'BOOTX64.EFI' -- env LIMINE_DIR="$t/lim" "$ct" -q

echo "release tools (make release): python3 and sha256sum are required"
expect python3-missing 1 'python3.*make release' -- env PYTHON3="$t/no-such-python" "$ct" -q
expect sha256sum-missing 1 'sha256sum.*make release' -- env SHA256SUM="$t/no-such-sha" "$ct" -q

echo "finding 2: CC and LD with arguments"
expect cc-with-args 0 '' -- env CC="clang --target=x86_64-elf -O2" "$ct" -q
expect cc-wrapper-and-args 0 '' -- env CC="env clang --target=x86_64-elf" "$ct" -q
expect ld-with-args 0 '' -- env LD="ld.lld -z norelro" "$ct" -q
expect cc-args-bad-first-word 1 'MISSING  C compiler' -- env CC="nonexistent-cc --target=x" "$ct" -q
expect cc-empty 1 'MISSING  C compiler' -- env CC=" " "$ct" -q

echo "finding 3: hung --version"
printf '#!/bin/sh\nsleep 30\n' > "$t/hang"; chmod +x "$t/hang"
if command -v timeout >/dev/null 2>&1; then
    expect hung-required 1 'hung' -- env XORRISO="$t/hang" CHECK_TOOLS_TIMEOUT=1 "$ct" -q
    printf '#!/bin/sh\nsleep 30\n' > "$t/git"; chmod +x "$t/git"
    expect hung-optional 0 'optional git' -- env PATH="$t:$PATH" CHECK_TOOLS_TIMEOUT=1 "$ct" -q
    rm -f "$t/git"
else
    echo "skip  hung cases (no timeout(1) on this host)"
fi
rm -f "$t/hang"

echo "finding 4: found but --version fails is a note, not a failure"
printf '#!/bin/sh\nexit 1\n' > "$t/badver"; chmod +x "$t/badver"
expect version-query-fails 0 'found, version query failed' -- env XORRISO="$t/badver" "$ct"
printf '#!/bin/sh\necho "usage: tool" >&2\nexit 2\n' > "$t/badver"
expect version-query-fails-output 0 'found, version query failed' -- env QEMU="$t/badver" "$ct"
rm -f "$t/badver"

echo "make >= 4.3"
for v in "GNU Make 4.2.1:1" "GNU Make 3.81:1" "BSD make:1" "GNU Make 4.3:0" "GNU Make 5.0:0"; do
    fake fm "${v%:*}"
    expect "make-${v%:*}" "${v#*:}" '' -- env MAKE="$t/fm" "$ct" -q
done
fake fm "GNU Make 4.2.1"
expect make-old-names-version 1 'found GNU Make 4.2' -- env MAKE="$t/fm" "$ct" -q
fake fm "GNU Make 4.4.1"
expect make-with-args 0 '' -- env MAKE="$t/fm -j4" "$ct" -q

echo "flags"
expect bad-flag 2 'usage' -- "$ct" -x
expect help 0 'usage' -- "$ct" -h

echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
