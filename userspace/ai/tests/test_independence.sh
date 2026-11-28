#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# test_independence.sh: the OS works with AI off (T040 phase 0, L13-W05).
# HOST-TESTED only: runs on the host with scratch roots, never inside Axiovarn or QEMU.
#
# Checks:
#   1. static scan: core paths reference none of axai, aictl, /ai/, /etc/ai (allowlist with reasons)
#   2. binaries in userspace/ai/build import no network or process-spawn symbols (nm -u)
#   3. end to end: axai --once with ceiling disabled, then with a missing config, on a scratch
#      root. The tree diff may show only ai/, ai/mode, ai/status/, ai/status/mode, ai/status/state.
# Missing tools or binaries are a FAILURE, never a skip.
# Env: AI_BUILD overrides the build dir (default userspace/ai/build).
set -u
LC_ALL=C
export LC_ALL

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
repo=$(cd "$here/../../.." && pwd)
build=${AI_BUILD:-$repo/userspace/ai/build}
allow=$here/independence-allow.txt

pass=0
fail=0
ok()  { pass=$((pass + 1)); echo "PASS $1"; }
bad() { fail=$((fail + 1)); echo "FAIL $1"; shift; for l in "$@"; do echo "     $l"; done; }
die() { echo "FATAL $*" >&2; echo "independence: FAILED (fatal) HOST-TESTED"; exit 1; }

echo "independence: HOST-TESTED on the host, scratch roots only, not run in Axiovarn or QEMU"

for tool in rg nm find sha256sum mktemp diff timeout sort; do
	command -v "$tool" >/dev/null 2>&1 || die "required tool missing: $tool"
done
[ -f "$allow" ] || die "allowlist missing: $allow"

tmp=$(mktemp -d "${TMPDIR:-/tmp}/ai-indep.XXXXXX") || die "mktemp failed"
case $tmp in /|"") die "bad scratch dir" ;; esac
trap 'rm -rf "$tmp"' EXIT

# ---------------------------------------------------------------- 1. static scan
scan_paths="kernel boot make Makefile Kconfig scripts userspace/init"
for p in $scan_paths; do
	[ -e "$repo/$p" ] || die "scan path missing: $p (the scan must not silently cover nothing)"
done
# Validate allowlist: three fields, nonempty reason.
allow_ok=1
n=0
while IFS= read -r line; do
	n=$((n + 1))
	case $line in ''|'#'*) continue ;; esac
	f1=${line%%|*}; rest=${line#*|}
	f2=${rest%%|*}; f3=${rest#*|}
	if [ "$rest" = "$line" ] || [ "$f3" = "$rest" ] || [ -z "$f1" ] || [ -z "$f2" ] || [ -z "${f3// /}" ]; then
		bad "allowlist line $n malformed or has no reason" "$line"
		allow_ok=0
	fi
done < "$allow"

pat='axai|aictl|/etc/ai|/ai([^A-Za-z0-9_]|$)'
hits=$tmp/hits.txt
( cd "$repo" && rg -n --no-heading --color never -e "$pat" $scan_paths ) > "$hits" 2> "$tmp/rg.err"
rc=$?
[ "$rc" -le 1 ] || die "rg failed (rc=$rc): $(cat "$tmp/rg.err")"
unexplained=()
allowed=0
while IFS= read -r h; do
	[ -n "$h" ] || continue
	hpath=${h%%:*}
	covered=0
	while IFS= read -r line; do
		case $line in ''|'#'*) continue ;; esac
		f1=${line%%|*}; rest=${line#*|}; f2=${rest%%|*}
		if [ "$f1" = "$hpath" ] && [ -n "$f2" ] && [[ $h == *"$f2"* ]]; then covered=1; break; fi
	done < "$allow"
	if [ $covered -eq 1 ]; then allowed=$((allowed + 1)); else unexplained+=("$h"); fi
done < "$hits"
if [ ${#unexplained[@]} -eq 0 ] && [ $allow_ok -eq 1 ]; then
	ok "1 static scan: core paths have no AI references ($allowed allowlisted)"
elif [ ${#unexplained[@]} -gt 0 ]; then
	bad "1 static scan: ${#unexplained[@]} unexplained AI reference(s) in core paths" "${unexplained[@]}"
fi

# ---------------------------------------------------------------- 2. imported symbols
bins="axai aictl"
forbidden='socket socketpair connect bind listen accept accept4 getaddrinfo gethostbyname gethostbyname2 execve execv execl execle execlp execvp execvpe fork vfork system popen posix_spawn posix_spawnp'
for b in $bins; do
	f=$build/$b
	if [ ! -f "$f" ] || [ ! -x "$f" ]; then
		bad "2 symbols: binary missing or not executable: $f (run make -C userspace/ai all first)"
		continue
	fi
	syms=$tmp/$b.undef
	if ! nm -u "$f" > "$syms" 2> "$tmp/nm.err"; then
		bad "2 symbols: nm -u failed on $f" "$(cat "$tmp/nm.err")"
		continue
	fi
	found=()
	while IFS= read -r s; do
		name=$(printf '%s\n' "$s" | sed -e 's/^[[:space:]]*[Uvw][[:space:]]*//' -e 's/[[:space:]].*//' -e 's/@.*//')
		for fb in $forbidden; do
			[ "$name" = "$fb" ] && found+=("$b imports $fb")
		done
	done < "$syms"
	if [ ${#found[@]} -eq 0 ]; then
		ok "2 symbols: $b imports no network or process-spawn symbols ($(wc -l < "$syms") undefined symbols checked)"
	else
		bad "2 symbols: $b imports forbidden symbols" "${found[@]}"
	fi
done

# ---------------------------------------------------------------- 3. end to end
snapshot() { # $1 root, $2 out file: path, type, mode, size, content hash
	( cd "$1" && find . -mindepth 1 -printf '%p %y %m %s\n' | sort > "$2.meta" &&
	  find . -type f -print0 | sort -z | xargs -0 -r sha256sum > "$2.sum" ) || return 1
	cat "$2.meta" "$2.sum" | sort > "$2"
}
make_root() { # $1 root, $2 "with" or "without" ceiling config
	mkdir -p "$1/etc" "$1/home/u" "$1/var/log" "$1/usr/bin"
	echo "canary-hostname" > "$1/etc/hostname"
	echo "canary log line" > "$1/var/log/messages"
	echo "canary file" > "$1/home/u/notes.txt"
	if [ "$2" = with ]; then
		mkdir -p "$1/etc/ai"
		echo disabled > "$1/etc/ai/mode"
	fi
}
e2e() { # $1 label, $2 with|without
	local label=$1 cfg=$2 root=$tmp/root-$1
	local ax=$build/axai
	if [ ! -x "$ax" ]; then bad "3 e2e ($label): axai missing: $ax"; return; fi
	make_root "$root" "$cfg"
	snapshot "$root" "$tmp/before-$label" || { bad "3 e2e ($label): snapshot before failed"; return; }
	timeout 10 "$ax" --once --root "$root" > "$tmp/out-$label.txt" 2>&1
	local rc=$?
	if [ $rc -ne 0 ]; then
		bad "3 e2e ($label): axai --once exited $rc (124 means it hung)" "$(head -5 "$tmp/out-$label.txt")"
		return
	fi
	snapshot "$root" "$tmp/after-$label" || { bad "3 e2e ($label): snapshot after failed"; return; }
	local problems=()
	# Anything removed or changed, or any added entry outside the allowed list, is a failure.
	local d
	d=$(diff "$tmp/before-$label.meta" "$tmp/after-$label.meta" | rg '^[<>] ' || true)
	while IFS= read -r l; do
		[ -n "$l" ] || continue
		local dir=${l:0:1} path
		path=$(printf '%s' "$l" | sed -e 's/^[<>] //' -e 's/ .*//')
		case $dir:$path in
			'>':./ai|'>':./ai/mode|'>':./ai/status|'>':./ai/status/mode|'>':./ai/status/state) ;;
			*) problems+=("$l") ;;
		esac
	done <<< "$d"
	d=$(diff "$tmp/before-$label.sum" "$tmp/after-$label.sum" | rg '^[<>] ' || true)
	while IFS= read -r l; do
		[ -n "$l" ] || continue
		local path=${l#*  }
		case $path in
			./ai/mode|./ai/status/mode|./ai/status/state) ;;
			*) problems+=("$l") ;;
		esac
	done <<< "$d"
	local m
	m=$(tr -d '[:space:]' < "$root/ai/mode" 2>/dev/null || true)
	[ "$m" = disabled ] || problems+=("ai/mode content is '$m', expected disabled")
	m=$(tr -d '[:space:]' < "$root/ai/status/mode" 2>/dev/null || true)
	[ "$m" = disabled ] || problems+=("ai/status/mode content is '$m', expected disabled")
	[ -f "$root/ai/status/state" ] || problems+=("ai/status/state missing")
	if [ ${#problems[@]} -eq 0 ]; then
		ok "3 e2e ($label): axai --once left the tree untouched except ai/mode, ai/status/mode, ai/status/state"
	else
		bad "3 e2e ($label): unexpected tree changes" "${problems[@]}"
	fi
}
e2e disabled with
e2e missing-config without

echo "independence: pass=$pass fail=$fail HOST-TESTED"
[ "$fail" -eq 0 ] && [ "$pass" -gt 0 ]
