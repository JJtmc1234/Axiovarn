#!/bin/sh
# check-tools.sh: read-only check of the Axiovarn build and test toolchain.
# Owner: L02-W09. Used by `make doctor`.
#
# Exit status: 0 if every required tool is present, 1 if any required tool is
# missing, 2 on bad usage. Optional tools only produce a note.
#
# Environment overrides (all optional):
#   CC LD MAKE      compiler, linker, make program names (defaults clang ld.lld make)
#   XORRISO QEMU PYTHON3 LIMINE   program names
#   OVMF_CODE       path to the OVMF CODE firmware file
#   LIMINE_DIR      directory holding limine-bios.sys, limine-bios-cd.bin,
#                   limine-uefi-cd.bin and BOOTX64.EFI
#
# This script never writes anything and never installs anything.

set -u

usage() {
    echo "usage: $0 [-q] [-h]"
    echo "  -q  quiet: print only problems and the final summary"
    echo "  -h  help"
}

quiet=0
while getopts qh opt; do
    case $opt in
        q) quiet=1 ;;
        h) usage; exit 0 ;;
        *) usage >&2; exit 2 ;;
    esac
done

: "${CC:=clang}"
: "${LD:=ld.lld}"
: "${MAKE:=make}"
: "${XORRISO:=xorriso}"
: "${QEMU:=qemu-system-x86_64}"
: "${PYTHON3:=python3}"
: "${LIMINE:=limine}"

missing=0
missing_list=""
optional_missing=""

say() { [ "$quiet" -eq 1 ] || printf '%s\n' "$*"; }

note_missing() {
    missing=$((missing + 1))
    missing_list="$missing_list $1"
}

# first line of "$@" output, trimmed
first_line() { "$@" 2>&1 | sed -n '1p'; }

# check_tool NAME PROGRAM REQUIRED(1|0) HINT [version args...]
check_tool() {
    name=$1; prog=$2; req=$3; hint=$4; shift 4
    if path=$(command -v "$prog" 2>/dev/null) && [ -x "$path" ]; then
        if [ $# -gt 0 ]; then
            ver=$(first_line "$path" "$@")
        else
            ver=""
        fi
        say "ok       $name  $path${ver:+  ($ver)}"
    elif [ "$req" -eq 1 ]; then
        printf 'MISSING  %s  (program "%s" not found in PATH)  %s\n' "$name" "$prog" "$hint"
        note_missing "$name"
    else
        printf 'optional %s  not found  %s\n' "$name" "$hint"
        optional_missing="$optional_missing $name"
    fi
}

say "Axiovarn tool check (read only)"
check_tool "C compiler (clang)"   "$CC"      1 "install clang"                        --version
check_tool "linker (ld.lld)"      "$LD"      1 "install lld"                          --version
check_tool "make"                 "$MAKE"    1 "install make"                         --version
# make must be GNU make 4.3 or newer: the top Makefile uses grouped targets (&:)
if mpath=$(command -v "$MAKE" 2>/dev/null) && [ -x "$mpath" ]; then
    mline=$("$mpath" --version 2>&1 | sed -n '1p')
    mver=$(printf '%s\n' "$mline" | sed -n 's/^GNU Make \([0-9][0-9]*\)\.\([0-9][0-9]*\).*/\1 \2/p')
    if [ -z "$mver" ]; then
        printf 'MISSING  make version  "%s" is not GNU Make, need GNU Make 4.3 or newer (found: %s)\n' "$MAKE" "${mline:-no version output}"
        note_missing "make>=4.3"
    else
        set -- $mver
        if [ "$1" -gt 4 ] || { [ "$1" -eq 4 ] && [ "$2" -ge 3 ]; }; then
            say "ok       make version  $1.$2 (>= 4.3 needed for grouped targets)"
        else
            printf 'MISSING  make version  found GNU Make %s.%s, need 4.3 or newer for grouped targets (&:)\n' "$1" "$2"
            note_missing "make>=4.3"
        fi
    fi
fi
check_tool "xorriso"              "$XORRISO" 1 "install xorriso, needed to build the ISO" --version
check_tool "qemu-system-x86_64"   "$QEMU"    1 "install qemu, needed to run and test" --version
check_tool "python3"              "$PYTHON3" 1 "install python, needed by axconfig"   --version
check_tool "limine"               "$LIMINE"  1 "install limine, needed to make the ISO bootable" --version
check_tool "git"                  git        0 "only needed for version stamps"       --version
check_tool "qemu-img"             qemu-img   0 "only needed to create VM disks"       --version

# OVMF CODE firmware (UEFI boot in QEMU)
ovmf=""
if [ -n "${OVMF_CODE:-}" ]; then
    if [ -r "$OVMF_CODE" ]; then
        ovmf=$OVMF_CODE
    else
        printf 'MISSING  OVMF CODE  OVMF_CODE=%s is not a readable file\n' "$OVMF_CODE"
        note_missing "OVMF_CODE"
        ovmf=-
    fi
else
    for f in \
        /usr/share/edk2/x64/OVMF_CODE.4m.fd \
        /usr/share/edk2/x64/OVMF_CODE.fd \
        /usr/share/edk2/ovmf/OVMF_CODE.fd \
        /usr/share/edk2-ovmf/x64/OVMF_CODE.fd \
        /usr/share/OVMF/OVMF_CODE_4M.fd \
        /usr/share/OVMF/OVMF_CODE.fd \
        /usr/share/ovmf/x64/OVMF_CODE.fd \
        /usr/share/qemu/OVMF_CODE.fd
    do
        if [ -r "$f" ]; then ovmf=$f; break; fi
    done
fi
case $ovmf in
    "") printf 'MISSING  OVMF CODE  no firmware found in the usual places, install edk2-ovmf or set OVMF_CODE=/path/to/OVMF_CODE.fd\n'
        note_missing "OVMF_CODE" ;;
    -)  ;;
    *)  say "ok       OVMF CODE  $ovmf" ;;
esac

# Limine boot files
ldir=""
if [ -n "${LIMINE_DIR:-}" ]; then
    ldir=$LIMINE_DIR
else
    for d in /usr/share/limine /usr/local/share/limine /usr/share/limine-bootloader; do
        if [ -d "$d" ]; then ldir=$d; break; fi
    done
fi
if [ -z "$ldir" ] || [ ! -d "$ldir" ]; then
    printf 'MISSING  limine files  no data directory found, install limine or set LIMINE_DIR\n'
    note_missing "limine-files"
else
    lmiss=""
    for f in limine-bios.sys limine-bios-cd.bin limine-uefi-cd.bin BOOTX64.EFI; do
        [ -r "$ldir/$f" ] || lmiss="$lmiss $f"
    done
    if [ -n "$lmiss" ]; then
        printf 'MISSING  limine files  %s lacks:%s\n' "$ldir" "$lmiss"
        note_missing "limine-files"
    else
        say "ok       limine files  $ldir"
    fi
fi

# KVM is useful but never required (QEMU falls back to TCG)
if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
    say "ok       KVM  /dev/kvm usable"
else
    printf 'optional KVM  /dev/kvm not usable, QEMU will be slow (TCG)\n'
    optional_missing="$optional_missing kvm"
fi

if [ "$missing" -gt 0 ]; then
    printf 'doctor: %d required item(s) missing:%s\n' "$missing" "$missing_list"
    exit 1
fi
if [ -n "$optional_missing" ]; then
    printf 'doctor: all required tools present, optional missing:%s\n' "$optional_missing"
else
    printf 'doctor: all required tools present\n'
fi
exit 0
