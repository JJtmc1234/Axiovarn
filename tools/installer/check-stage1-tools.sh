#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# check-stage1-tools.sh: verify the host tools and firmware files that installer
# prototype stage 1 (mkimage + QEMU boot tests) needs. Fails loudly (exit 1) and
# names every missing item. A missing tool is never a pass and never a skip.
# It only runs `--version`-style probes, never opens any block device, and writes nothing.
#
# Overrides (environment): OVMF_CODE, OVMF_VARS, SEABIOS, LIMINE_DIR.
# Exit: 0 all present, 1 something missing, 2 usage.

set -u
[ $# -eq 0 ] || { echo "usage: $0 (no arguments; see header for env overrides)" >&2; exit 2; }

missing=0
miss() { echo "MISSING: $1" >&2; missing=$((missing + 1)); }
ok() { echo "ok: $1"; }

for t in sgdisk mformat mcopy mdir limine qemu-system-x86_64 qemu-img; do
    if p=$(command -v "$t"); then ok "$t ($p)"; else miss "tool $t"; fi
done

# first_file OVERRIDE CANDIDATES...: a non-empty override is strict (no fallback).
first_file() {
    ov=$1; shift
    if [ -n "$ov" ]; then [ -f "$ov" ] && { echo "$ov"; return 0; }; return 1; fi
    for f in "$@"; do [ -f "$f" ] && { echo "$f"; return 0; }; done
    return 1
}

if f=$(first_file "${OVMF_CODE:-}" /usr/share/edk2/x64/OVMF_CODE.4m.fd /usr/share/OVMF/x64/OVMF_CODE.4m.fd \
        /usr/share/OVMF/OVMF_CODE_4M.fd /usr/share/edk2-ovmf/x64/OVMF_CODE.fd /usr/share/qemu/OVMF_CODE.fd); then
    ok "OVMF code: $f"
else miss "OVMF_CODE firmware (set OVMF_CODE=...)"; fi

if f=$(first_file "${OVMF_VARS:-}" /usr/share/edk2/x64/OVMF_VARS.4m.fd /usr/share/OVMF/x64/OVMF_VARS.4m.fd \
        /usr/share/OVMF/OVMF_VARS_4M.fd /usr/share/edk2-ovmf/x64/OVMF_VARS.fd /usr/share/qemu/OVMF_VARS.fd); then
    ok "OVMF vars template: $f"
else miss "OVMF_VARS template (set OVMF_VARS=...)"; fi

# SeaBIOS: qemu's default BIOS image (bios-256k.bin) for the BIOS boot test.
if f=$(first_file "${SEABIOS:-}" /usr/share/qemu/bios-256k.bin /usr/share/seabios/bios-256k.bin \
        /usr/share/seabios/bios.bin); then
    ok "SeaBIOS: $f"
else miss "SeaBIOS bios-256k.bin (set SEABIOS=...)"; fi

ld=${LIMINE_DIR:-/usr/share/limine}
for f in limine-bios.sys BOOTX64.EFI; do
    if [ -f "$ld/$f" ]; then ok "limine file $ld/$f"; else miss "limine file $ld/$f"; fi
done

# KVM is optional for correctness (TCG works) but report it; not counted as missing.
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then echo "info: /dev/kvm usable"; else echo "info: /dev/kvm not usable, tests would run under TCG (slower)"; fi

if [ "$missing" -ne 0 ]; then
    echo "FAIL: $missing item(s) missing, stage 1 cannot run" >&2
    exit 1
fi
echo "PASS: all stage 1 tools and firmware present (presence only; nothing was booted)"
