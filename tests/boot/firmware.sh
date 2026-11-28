#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Axiovarn boot-test harness: OVMF (UEFI) firmware discovery and per-run VARS copy.
# Owner: L08-W11. See agents/L08/T004-PLAN.md.
#
# Usage:
#   firmware.sh            print OVMF CODE path; ensure per-run VARS copy exists
#   firmware.sh --code     same as above
#   firmware.sh --vars     print path of the per-run VARS copy (creating it)
#   firmware.sh --env      print shell-evaluable AXV_OVMF_CODE=... / AXV_OVMF_VARS=...
#   firmware.sh --list     list every CODE/VARS pair found on this host
#
# Environment:
#   AXV_RUN_DIR     required except for --list; the per-run VARS copy is
#                   $AXV_RUN_DIR/OVMF_VARS.fd (created with mkdir -p)
#   AXV_OVMF_CODE   override CODE path (AXV_OVMF_VARS must then be set too)
#   AXV_OVMF_VARS   override VARS template path
#
# The host copy of VARS is never written: only the copy in AXV_RUN_DIR is.
# Secure-boot builds (*secboot*) are never auto-selected.
# Exit codes: 0 ok, 2 usage error, 3 no firmware found / bad override.
set -u

# "CODE|VARS" template pairs, most preferred first. CODE and VARS must be the
# same build variant (4M with 4M), so they are only ever used as pairs.
PAIRS=(
  "/usr/share/edk2/x64/OVMF_CODE.4m.fd|/usr/share/edk2/x64/OVMF_VARS.4m.fd"       # Arch
  "/usr/share/edk2/ovmf/OVMF_CODE_4M.fd|/usr/share/edk2/ovmf/OVMF_VARS_4M.fd"     # Fedora/RHEL
  "/usr/share/OVMF/OVMF_CODE_4M.fd|/usr/share/OVMF/OVMF_VARS_4M.fd"               # Debian/Ubuntu
  "/usr/share/OVMF/x64/OVMF_CODE.4m.fd|/usr/share/OVMF/x64/OVMF_VARS.4m.fd"
  "/usr/share/ovmf/OVMF_CODE_4M.fd|/usr/share/ovmf/OVMF_VARS_4M.fd"
  "/usr/share/ovmf/x64/OVMF_CODE.4m.fd|/usr/share/ovmf/x64/OVMF_VARS.4m.fd"
  "/usr/share/edk2-ovmf/x64/OVMF_CODE.4m.fd|/usr/share/edk2-ovmf/x64/OVMF_VARS.4m.fd"
  "/usr/share/edk2/ovmf/OVMF_CODE.fd|/usr/share/edk2/ovmf/OVMF_VARS.fd"          # Fedora older
  "/usr/share/edk2-ovmf/x64/OVMF_CODE.fd|/usr/share/edk2-ovmf/x64/OVMF_VARS.fd"   # Arch older / Gentoo
  "/usr/share/OVMF/OVMF_CODE.fd|/usr/share/OVMF/OVMF_VARS.fd"                     # Debian older
  "/usr/share/ovmf/OVMF_CODE.fd|/usr/share/ovmf/OVMF_VARS.fd"
  "/usr/share/qemu/OVMF_CODE.fd|/usr/share/qemu/OVMF_VARS.fd"
  "/usr/share/edk2/x64/OVMF_CODE.fd|/usr/share/edk2/x64/OVMF_VARS.fd"
)

die() { echo "firmware.sh: $1" >&2; exit "${2:-3}"; }

find_pair() {  # sets CODE and VARS
  if [[ -n "${AXV_OVMF_CODE:-}" || -n "${AXV_OVMF_VARS:-}" ]]; then
    [[ -n "${AXV_OVMF_CODE:-}" && -n "${AXV_OVMF_VARS:-}" ]] ||
      die "AXV_OVMF_CODE and AXV_OVMF_VARS must be set together"
    [[ -r $AXV_OVMF_CODE ]] || die "AXV_OVMF_CODE not readable: $AXV_OVMF_CODE"
    [[ -r $AXV_OVMF_VARS ]] || die "AXV_OVMF_VARS not readable: $AXV_OVMF_VARS"
    CODE=$AXV_OVMF_CODE VARS=$AXV_OVMF_VARS
    return
  fi
  local p
  for p in "${PAIRS[@]}"; do
    if [[ -r ${p%%|*} && -r ${p##*|} ]]; then
      CODE=${p%%|*} VARS=${p##*|}
      return
    fi
  done
  die "no OVMF firmware found (install edk2-ovmf/ovmf, or set AXV_OVMF_CODE and AXV_OVMF_VARS)"
}

make_vars() {  # copies VARS template into the run dir if not already there
  [[ -n "${AXV_RUN_DIR:-}" ]] || die "AXV_RUN_DIR is not set" 2
  mkdir -p -- "$AXV_RUN_DIR" || die "cannot create AXV_RUN_DIR: $AXV_RUN_DIR"
  RUN_VARS=$AXV_RUN_DIR/OVMF_VARS.fd
  if [[ ! -e $RUN_VARS ]]; then
    # pristine template every run; --reflink where the filesystem supports it
    tmp=$RUN_VARS.tmp.$$
    if ! cp --reflink=auto -- "$VARS" "$tmp" ||
       ! chmod u+rw -- "$tmp" ||
       ! mv -- "$tmp" "$RUN_VARS"; then
      rm -f -- "$tmp"
      die "cannot create $RUN_VARS"
    fi
  fi
}

mode=${1:---code}
case $mode in
  --list)
    for p in "${PAIRS[@]}"; do
      [[ -r ${p%%|*} && -r ${p##*|} ]] && echo "${p%%|*} ${p##*|}"
    done
    exit 0 ;;
  --code|--vars|--env) ;;
  -h|--help) sed -n '3,21p' "$0"; exit 0 ;;
  *) die "unknown option: $mode" 2 ;;
esac

find_pair
make_vars
case $mode in
  --code) echo "$CODE" ;;
  --vars) echo "$RUN_VARS" ;;
  --env)  printf 'AXV_OVMF_CODE=%q\nAXV_OVMF_VARS=%q\n' "$CODE" "$RUN_VARS" ;;
esac
