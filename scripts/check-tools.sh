#!/bin/sh
# SPDX-License-Identifier: MIT
# check-tools.sh: read-only check of the Axiovarn build and test toolchain.
# Owner: L02-W09. Used by `make doctor`.
#
# Exit status: 0 if every required tool is present, 1 if any required tool is
# missing, 2 on bad usage. Optional tools only produce a note.
#
# Environment overrides (all optional):
#   CC LD MAKE      compiler, linker, make program names (defaults clang ld.lld make)
#   XORRISO QEMU PYTHON3 LIMINE SHA256SUM   program names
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
: "${SHA256SUM:=sha256sum}"

missing=0
missing_list=""
optional_missing=""

say() { [ "$quiet" -eq 1 ] || printf '%s\n' "$*"; }

note_missing() {
    missing=$((missing + 1))
    missing_list="$missing_list $1"
}

# usable_file PATH: a regular, readable, non-empty file (not a directory, not 0 bytes)
usable_file() { [ -f "$1" ] && [ -r "$1" ] && [ -s "$1" ]; }

TIMEOUT_SECS=${CHECK_TOOLS_TIMEOUT:-5}
if command -v timeout >/dev/null 2>&1; then
    have_timeout=1
else
    have_timeout=0
fi

# run_version PATH: runs "PATH --version" with a time limit.
# Sets VER_LINE (first output line) and VER_RC (124 means it hung).
run_version() {
    if [ "$have_timeout" -eq 1 ]; then
        VER_OUT=$(timeout "$TIMEOUT_SECS" "$1" --version 2>&1 </dev/null)
    else
        VER_OUT=$("$1" --version 2>&1 </dev/null)
    fi
    VER_RC=$?
    VER_LINE=$(printf '%s\n' "$VER_OUT" | sed -n '1p')
}

# check_tool NAME PROGRAM REQUIRED(1|0) HINT
# PROGRAM may carry arguments (CC="ccache clang --target=x86_64-elf").
# Only its first word is looked up and run.
check_tool() {
    name=$1; prog=$2; req=$3; hint=$4
    # shellcheck disable=SC2086
    set -- $prog
    word=${1:-}
    if [ -z "$word" ]; then
        path=""
    else
        path=$(command -v "$word" 2>/dev/null) || path=""
    fi
    if [ -n "$path" ] && [ -x "$path" ] && [ ! -d "$path" ]; then
        run_version "$path"
        if [ "$VER_RC" -eq 124 ] && [ "$have_timeout" -eq 1 ]; then
            if [ "$req" -eq 1 ]; then
                printf 'MISSING  %s  %s hung: "--version" did not finish in %ss\n' "$name" "$path" "$TIMEOUT_SECS"
                note_missing "$name"
            else
                printf 'optional %s  %s hung: "--version" did not finish in %ss\n' "$name" "$path" "$TIMEOUT_SECS"
                optional_missing="$optional_missing $name"
            fi
        elif [ "$VER_RC" -ne 0 ]; then
            # found but "--version" failed: some tools have odd version flags, so only a note
            say "ok       $name  $path  (found, version query failed, exit $VER_RC)"
        else
            say "ok       $name  $path${VER_LINE:+  ($VER_LINE)}"
        fi
    elif [ "$req" -eq 1 ]; then
        printf 'MISSING  %s  (program "%s" not found in PATH)  %s\n' "$name" "$word" "$hint"
        note_missing "$name"
    else
        printf 'optional %s  not found  %s\n' "$name" "$hint"
        optional_missing="$optional_missing $name"
    fi
}

say "Axiovarn tool check (read only)"
check_tool "C compiler (clang)"   "$CC"      1 "install clang"
check_tool "linker (ld.lld)"      "$LD"      1 "install lld"
check_tool "make"                 "$MAKE"    1 "install make"
# make must be GNU make 4.3 or newer: the top Makefile uses grouped targets (&:)
# shellcheck disable=SC2086
set -- $MAKE
mword=${1:-}
if [ -n "$mword" ] && mpath=$(command -v "$mword" 2>/dev/null) && [ -x "$mpath" ] && [ ! -d "$mpath" ]; then
    run_version "$mpath"
    mline=$VER_LINE
    mver=$(printf '%s\n' "$mline" | sed -n 's/^GNU Make \([0-9][0-9]*\)\.\([0-9][0-9]*\).*/\1 \2/p')
    if [ "$VER_RC" -eq 124 ] && [ "$have_timeout" -eq 1 ]; then
        : # already reported as hung by check_tool above
    elif [ -z "$mver" ]; then
        printf 'MISSING  make version  "%s" is not GNU Make, need GNU Make 4.3 or newer (found: %s)\n' "$mword" "${mline:-no version output}"
        note_missing "make>=4.3"
    else
        # shellcheck disable=SC2086
        set -- $mver
        if [ "$1" -gt 4 ] || { [ "$1" -eq 4 ] && [ "$2" -ge 3 ]; }; then
            say "ok       make version  $1.$2 (>= 4.3 needed for grouped targets)"
        else
            printf 'MISSING  make version  found GNU Make %s.%s, need 4.3 or newer for grouped targets (&:)\n' "$1" "$2"
            note_missing "make>=4.3"
        fi
    fi
fi
check_tool "xorriso"              "$XORRISO" 1 "install xorriso, needed to build the ISO"
check_tool "qemu-system-x86_64"   "$QEMU"    1 "install qemu, needed to run and test"
check_tool "python3"              "$PYTHON3" 1 "install python, needed by axconfig and make release"
check_tool "limine"               "$LIMINE"  1 "install limine, needed to make the ISO bootable"
check_tool "sha256sum"             "$SHA256SUM" 1 "install coreutils, needed by make release"
check_tool "git"                  git        0 "only needed for version stamps"
check_tool "qemu-img"             qemu-img   0 "only needed to create VM disks"

# OVMF CODE firmware (UEFI boot in QEMU)
ovmf=""
if [ -n "${OVMF_CODE:-}" ]; then
    if usable_file "$OVMF_CODE"; then
        ovmf=$OVMF_CODE
    else
        printf 'MISSING  OVMF CODE  OVMF_CODE=%s is not a readable non-empty regular file\n' "$OVMF_CODE"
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
        if usable_file "$f"; then ovmf=$f; break; fi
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
        usable_file "$ldir/$f" || lmiss="$lmiss $f"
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
