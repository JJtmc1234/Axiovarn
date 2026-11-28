#!/bin/sh
# SPDX-License-Identifier: MIT
# Axiovarn release packager (T036, owner L02-W10).
#
# Usage: scripts/release.sh [--help]
#
# Packages a built and tested ISO into $AXV_OUT/<version>/ :
#   axiovarn-<version>.iso   copy of the ISO
#   SHA256SUMS               sha256sum -c compatible (ISO, manifest.json, RELEASE-NOTES.md)
#   manifest.json            stable key order, no wall clock, no host data
#   RELEASE-NOTES.md         version, commit, git log since the previous release, limitations, tests
# The whole directory is built in a private staging directory inside $AXV_OUT and moved into
# place with one rename, so a release is either complete or absent. An existing version
# directory is never overwritten (exit 1).
#
# Environment (all paths absolute):
#   AXV_BUILD        build dir holding axiovarn.iso and kernel.elf (and config.mk)  [required]
#   AXV_CONFIG       the .config used for the build                                  [required]
#   AXV_OUT          release directory; everything is written below it             [required]
#   AXV_TEST_JSON    file with the `axv-test --json` report (schema 1)               [required]
#   TEST_STATUS      exit status of axv-test; anything but 0 refuses the release     [required]
#   SOURCE_DATE_EPOCH  timestamp for the manifest; default: HEAD commit time (see version.sh). It is
#                    always set and exported here and recorded in the manifest. The ISO itself must
#                    have been built with the same value (scripts/version.sh --epoch prints it).
#   AXV_ISO, AXV_KERNEL  override $AXV_BUILD/axiovarn.iso and $AXV_BUILD/kernel.elf
#   ALLOW_DIRTY=1    allow a dirty tree: version gets -dirty, manifest says "dirty": true
#   ALLOW_UNPUSHED=1 allow HEAD not on origin/main: version gets -unpushed, manifest says
#                    "reproducible_from_origin": false
#   RELEASE_NOTES_MAX  most commits listed in the notes, newest first (digits only, default 50)
#   CC, LD, XORRISO, LIMINE, MAKE   tools whose first --version line goes into the manifest
#   AX_VERSION_BASE, AX_DEV_N       passed through to scripts/version.sh
#
# Checks (refusal = exit 1, nothing written): tests failed, dirty tree, HEAD not an ancestor of
# refs/remotes/origin/main (read-only; this script never runs git fetch or push), target version
# directory exists, a home path or hostname would appear in the output.
# Exit status: 0 released; 1 refused; 2 bad usage or missing/invalid input.
# `make release` should treat only exit 0 as green (e.g. only then update latest-good).
set -eu

die()    { echo "release: $*" >&2; exit 1; }
usage()  { echo "release: $*" >&2; exit 2; }

case ${1:-} in
-h|--help) sed -n '3,37p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
'') ;;
*) usage "unknown argument: $1 (configuration is by environment, see --help)" ;;
esac

here=$(cd "$(dirname "$0")" && pwd -P)
root=$(cd "$here/.." && pwd -P)

need_abs() { # NAME VALUE
	[ -n "$2" ] || usage "$1 is required"
	case $2 in /*) ;; *) usage "$1 must be an absolute path, got '$2'" ;; esac
	case $2 in */../*|*/..|*/./*|*/.) usage "$1 must not contain . or .. components" ;; esac
}
notes_max=${RELEASE_NOTES_MAX:-50}
case $notes_max in ''|*[!0-9]*) usage "RELEASE_NOTES_MAX must be digits only, got '$notes_max'" ;; esac
[ ${#notes_max} -le 6 ] || usage "RELEASE_NOTES_MAX is too large"
need_abs AXV_BUILD "${AXV_BUILD:-}"
need_abs AXV_CONFIG "${AXV_CONFIG:-}"
need_abs AXV_OUT "${AXV_OUT:-}"
need_abs AXV_TEST_JSON "${AXV_TEST_JSON:-}"
iso_src=${AXV_ISO:-$AXV_BUILD/axiovarn.iso}
kern_src=${AXV_KERNEL:-$AXV_BUILD/kernel.elf}
need_abs AXV_ISO "$iso_src"
need_abs AXV_KERNEL "$kern_src"
[ -n "${TEST_STATUS+x}" ] || usage "TEST_STATUS is required (exit status of axv-test)"
case $TEST_STATUS in ''|*[!0-9]*) usage "TEST_STATUS must be a number, got '$TEST_STATUS'" ;; esac
for f in "$iso_src" "$kern_src" "$AXV_CONFIG" "$AXV_TEST_JSON" "$root/docs/KNOWN-LIMITATIONS.md"; do
	[ -f "$f" ] || usage "missing input file: $f"
done
[ -d "$AXV_OUT" ] || usage "AXV_OUT is not a directory: $AXV_OUT"
command -v python3 >/dev/null 2>&1 || usage "python3 is required"
command -v sha256sum >/dev/null 2>&1 || usage "sha256sum is required"

# --- gates -------------------------------------------------------------------
[ "$TEST_STATUS" -eq 0 ] || die "tests failed (TEST_STATUS=$TEST_STATUS); refusing to release"
python3 -I - "$AXV_TEST_JSON" <<'PY' || exit $?
import json, sys
try:
    r = json.load(open(sys.argv[1], encoding="utf-8"))
    cases = r["cases"]; assert r["schema"] == 1 and isinstance(cases, list)
except Exception as e:
    print("release: test result file is not an axv-test --json report: %r" % (e,), file=sys.stderr); sys.exit(2)
bad = [c.get("name", "?") for c in cases if c.get("outcome") != "pass"]
if r.get("ok") is not True or bad or not cases:
    print("release: test report is not all green (ok=%r, %d cases, not passing: %s); refusing to release"
          % (r.get("ok"), len(cases), ", ".join(map(str, bad)) or "none"), file=sys.stderr)
    sys.exit(1)
PY

vinfo=$(AX_CONFIG_MK="${AX_CONFIG_MK:-$AXV_BUILD/config.mk}" CONFIG="$AXV_CONFIG" BUILD="$AXV_BUILD" \
	"$here/version.sh" --print -c "$AXV_CONFIG") || usage "scripts/version.sh failed"
vget() { printf '%s\n' "$vinfo" | sed -n "s/^$1=//p"; }
commit=$(vget AX_GIT_COMMIT); dirty=$(vget AX_GIT_DIRTY); chash=$(vget AX_CONFIG_HASH)
epoch=$(vget AX_BUILD_EPOCH); version=$(AX_CONFIG_MK="${AX_CONFIG_MK:-$AXV_BUILD/config.mk}" \
	CONFIG="$AXV_CONFIG" BUILD="$AXV_BUILD" "$here/version.sh" --string -c "$AXV_CONFIG")
SOURCE_DATE_EPOCH=$epoch; export SOURCE_DATE_EPOCH
[ "$commit" != unknown ] || die "not a git checkout with a commit; cannot release"

if [ "$dirty" = 1 ] && [ "${ALLOW_DIRTY:-}" != 1 ]; then
	die "working tree is dirty; commit first or set ALLOW_DIRTY=1 (version and manifest will say dirty)"
fi

unpushed=0
if ! git -C "$root" merge-base --is-ancestor "$commit" refs/remotes/origin/main >/dev/null 2>&1; then
	if [ "${ALLOW_UNPUSHED:-}" = 1 ]; then
		unpushed=1; version=$version-unpushed
	else
		die "run git fetch; HEAD is not on origin/main (or origin/main is unknown). ALLOW_UNPUSHED=1 overrides and marks the release -unpushed"
	fi
fi

case $version in *[!A-Za-z0-9.+-]*|'') usage "unsafe version string '$version'" ;; esac
iso_name=axiovarn-$version.iso
final=$AXV_OUT/$version
[ ! -e "$final" ] && [ ! -L "$final" ] || die "$final already exists; releases are never overwritten"

# --- tools -------------------------------------------------------------------
tool_ver() { # NAME COMMAND ARGS...  -> NAME=<first output line>
	n=$1; shift
	v=$( { "$@" 2>&1 || true; } | sed -n '1p' | cut -c1-120)
	printf '%s=%s\n' "$n" "$v"
}
tools=$(
	tool_ver cc "${CC:-clang}" --version
	tool_ver ld "${LD:-ld.lld}" --version
	tool_ver xorriso "${XORRISO:-xorriso}" -version
	tool_ver limine "${LIMINE:-limine}" --version
	tool_ver make "${MAKE:-make}" --version
)

# --- stage -------------------------------------------------------------------
stage=$(mktemp -d "$AXV_OUT/.stage.XXXXXX") || usage "cannot create a staging directory in $AXV_OUT"
cleanup() { [ -n "${stage:-}" ] && [ -d "$stage" ] && [ ! -L "$stage" ] && rm -rf -- "$stage"; return 0; }
trap cleanup EXIT; trap 'exit 130' INT; trap 'exit 143' TERM

mk=${AX_CONFIG_MK:-$AXV_BUILD/config.mk}
if [ -f "$mk" ]; then cfgfile=$mk; cfgsrc=config.mk; else cfgfile=$AXV_CONFIG; cfgsrc=.config; fi

cp -- "$iso_src" "$stage/$iso_name"
host=$(hostname 2>/dev/null || uname -n 2>/dev/null || true)
RM_ROOT=$root RM_OUT=$AXV_OUT RM_STAGE=$stage RM_VERSION=$version RM_COMMIT=$commit RM_DIRTY=$dirty \
RM_UNPUSHED=$unpushed RM_EPOCH=$epoch RM_ISO=$stage/$iso_name RM_ISO_NAME=$iso_name RM_KERNEL=$kern_src \
RM_CONFIG_HASH=$chash RM_CONFIG_FILE=$cfgfile RM_CONFIG_SRC=$cfgsrc RM_TEST_JSON=$AXV_TEST_JSON \
RM_LIMITS=$root/docs/KNOWN-LIMITATIONS.md RM_TOOLS=$tools RM_HOSTNAME=$host RM_NOTES_MAX=$notes_max \
	python3 -I "$here/release-manifest.py" || exit $?
( cd "$stage" && sha256sum "$iso_name" manifest.json RELEASE-NOTES.md > SHA256SUMS )
# mktemp makes the staging dir 0700: normalize modes so the result does not depend on umask.
find "$stage" -type d -exec chmod 755 {} +
find "$stage" -type f -exec chmod 644 {} +

# --- leak check: the repo rule applies to release output --------------------
leak=0
for f in manifest.json RELEASE-NOTES.md SHA256SUMS; do
	if [ -n "${HOME:-}" ] && [ "$HOME" != / ] && grep -qF -- "$HOME" "$stage/$f"; then echo "release: $f contains the home directory" >&2; leak=1; fi
	if grep -q '/home/' "$stage/$f"; then echo "release: $f contains a /home/ path" >&2; leak=1; fi
	if [ -n "$host" ] && grep -qiw -- "$host" "$stage/$f"; then echo "release: $f contains the hostname" >&2; leak=1; fi
done
[ "$leak" -eq 0 ] || die "refusing to release: host-specific data in the output"

[ ! -e "$final" ] && [ ! -L "$final" ] || die "$final appeared while staging; not overwriting"
mv -- "$stage" "$final"
stage=
echo "release: wrote $final"
echo "$version"
