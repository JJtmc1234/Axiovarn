#!/bin/sh
# SPDX-License-Identifier: MIT
# Axiovarn version stamp generator (T002, owner L02-W10).
#
# Usage: scripts/version.sh [-o FILE] [-c CONFIG] [--print|--string|--help]
#   default      write build/generated/ax/version.h (only rewritten if content changed)
#   -o FILE      output header path   (env AX_VERSION_H)
#   -c CONFIG    fallback config file (env CONFIG, default .config)
#   -m CONFIG_MK generated config (env AX_CONFIG_MK, default $BUILD/config.mk)
#   --print      print KEY=VALUE lines instead of writing a header
#   --string     print only the version string, e.g. 0.0.1-dev.42+g1a2b3c4-dirty
#   --epoch      print only the build timestamp (SOURCE_DATE_EPOCH if set, else HEAD commit
#                time): `export SOURCE_DATE_EPOCH=$(scripts/version.sh --epoch)` before mkiso.sh
#
# Environment:
#   AX_VERSION_BASE  base version, default 0.0.1
#   AX_DEV_N         dev counter N; default = number of commits in HEAD (0 outside git)
#   SOURCE_DATE_EPOCH  build timestamp (reproducible builds). Otherwise the HEAD commit
#                    time is used, even for a dirty tree, and 0 outside git. Wall-clock
#                    time is never written, so version.h is stable between runs.
#   BUILD            build dir, default build; if relative it is resolved against the
#                    repo root (not the cwd). -o and -c paths are relative to the cwd.
#   Config hash: sha256 of the normalized option lines (comments, blanks and order
#   ignored) of config.mk if it exists, else of the fallback .config, else "none".
#   Dirty check ignores build/, agents/, .config and .config.old (the config is
#   covered by AX_CONFIG_HASH). N is the commit count of HEAD: shallow clones differ.
#
# Output macros: AX_VERSION_BASE, AX_VERSION_DEV, AX_VERSION (full string),
#   AX_GIT_COMMIT (full sha or "unknown"), AX_GIT_SHORT, AX_GIT_DIRTY (0/1),
#   AX_CONFIG_HASH (sha256 of config or "none"), AX_BUILD_EPOCH, AX_BUILD_DATE (UTC ISO 8601).
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
BUILD=${BUILD:-build}
case $BUILD in /*) ;; *) BUILD=$root/$BUILD ;; esac
out=${AX_VERSION_H:-$BUILD/generated/ax/version.h}
cfg=${CONFIG:-.config}
mk=${AX_CONFIG_MK:-$BUILD/config.mk}
mode=header
while [ $# -gt 0 ]; do
	case $1 in
	-o) [ $# -ge 2 ] || { echo "version.sh: -o needs an argument" >&2; exit 2; }; out=$2; shift ;;
	-c) [ $# -ge 2 ] || { echo "version.sh: -c needs an argument" >&2; exit 2; }; cfg=$2; shift ;;
	--print) mode=print ;;
	--string) mode=string ;;
	--epoch) mode=epoch ;;
	-m) [ $# -ge 2 ] || { echo "version.sh: -m needs an argument" >&2; exit 2; }; mk=$2; shift ;;
	-h|--help) sed -n '3,28p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
	*) echo "version.sh: unknown argument: $1" >&2; exit 2 ;;
	esac
	shift
done

base=${AX_VERSION_BASE:-0.0.1}
case $base in *[!0-9.]*|'') echo "version.sh: bad AX_VERSION_BASE '$base'" >&2; exit 2 ;; esac

git_() { git -C "$root" "$@" 2>/dev/null; }

commit=unknown short=unknown dirty=0 n=0 commit_epoch=
if git_ rev-parse --git-dir >/dev/null; then
	if c=$(git_ rev-parse HEAD); then
		commit=$c
		short=$(git_ rev-parse --short=9 HEAD)
		n=$(git_ rev-list --count HEAD || echo 0)
		commit_epoch=$(git_ log -1 --format=%ct || true)
	fi
	# Dirty = tracked changes or untracked non-ignored files outside the build dir.
	if [ -n "$(git_ status --porcelain --untracked-files=normal -- . ':(exclude)build' ':(exclude)agents' ':(exclude).config' ':(exclude).config.old')" ]; then
		dirty=1
	fi
fi
n=${AX_DEV_N:-$n}
case $n in *[!0-9]*|'') echo "version.sh: bad AX_DEV_N '$n'" >&2; exit 2 ;; esac

# Hash only the option lines, sorted, so comments and ordering do not change the hash.
# config.mk: CONFIG_X=value. .config: CONFIG_X=value and "# CONFIG_X is not set".
sha256_() { if command -v sha256sum >/dev/null 2>&1; then sha256sum; else shasum -a 256; fi | cut -d' ' -f1; }
if [ -f "$mk" ]; then
	chash=$(LC_ALL=C grep -E '^CONFIG_' "$mk" | LC_ALL=C sort | sha256_ || true)
elif [ -f "$cfg" ]; then
	chash=$(LC_ALL=C grep -E '^(CONFIG_|# CONFIG_[A-Za-z0-9_]+ is not set$)' "$cfg" | LC_ALL=C sort | sha256_ || true)
else
	chash=none
fi

if [ -n "${SOURCE_DATE_EPOCH:-}" ]; then
	epoch=$SOURCE_DATE_EPOCH
else
	epoch=${commit_epoch:-0}
fi
case $epoch in *[!0-9]*|'') echo "version.sh: bad timestamp '$epoch'" >&2; exit 2 ;; esac
[ ${#epoch} -le 12 ] || { echo "version.sh: timestamp '$epoch' out of range" >&2; exit 2; }
date_=$(date -u -d "@$epoch" +%Y-%m-%dT%H:%M:%SZ 2>/dev/null || date -u -r "$epoch" +%Y-%m-%dT%H:%M:%SZ) ||
	{ echo "version.sh: cannot format timestamp '$epoch'" >&2; exit 2; }

dev=$base-dev.$n
full=$dev
[ "$commit" != unknown ] && full=$full+g$short
[ "$dirty" = 1 ] && full=$full-dirty

case $mode in
string) echo "$full"; exit 0 ;;
epoch) echo "$epoch"; exit 0 ;;
print)
	cat <<EOF
AX_VERSION_BASE=$base
AX_VERSION_DEV=$dev
AX_VERSION=$full
AX_GIT_COMMIT=$commit
AX_GIT_SHORT=$short
AX_GIT_DIRTY=$dirty
AX_CONFIG_HASH=$chash
AX_BUILD_EPOCH=$epoch
AX_BUILD_DATE=$date_
EOF
	exit 0 ;;
esac

tmp=$out.tmp.$$
mkdir -p "$(dirname "$out")"
trap 'rm -f "$tmp"' EXIT
cat > "$tmp" <<EOF
/* Generated by scripts/version.sh. Do not edit. */
#ifndef AX_VERSION_H
#define AX_VERSION_H
#define AX_VERSION_BASE  "$base"
#define AX_VERSION_DEV   "$dev"
#define AX_VERSION       "$full"
#define AX_GIT_COMMIT    "$commit"
#define AX_GIT_SHORT     "$short"
#define AX_GIT_DIRTY     $dirty
#define AX_CONFIG_HASH   "$chash"
#define AX_BUILD_EPOCH   ${epoch}ULL
#define AX_BUILD_DATE    "$date_"
#endif
EOF
# Keep the old file (and its mtime) when nothing changed, so make does not rebuild.
if [ -f "$out" ] && cmp -s "$tmp" "$out"; then rm -f "$tmp"; else mv "$tmp" "$out"; fi
trap - EXIT
