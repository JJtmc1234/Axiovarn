# SPDX-License-Identifier: MIT
# Shared helpers for tests/make. Sourced, not executed.
# Every test builds a throwaway sandbox: a copy of the real top-level Makefile and make/*.mk
# plus STUB delegate scripts that log what they were called with. Nothing here touches the real tree.
AX_ROOT=${AX_ROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)}
# Hermetic: when run via `make check-make`, the outer make exports ARCH/BUILD/KERNEL/ISO/AXV_*/MAKEFLAGS
# into our environment. Those would override the sandbox Makefile's ?= defaults, so drop them.
unset ARCH BUILD KERNEL ISO CONFIG CC LD CFLAGS J V AXV_ISO AXV_BUILD AXV_CONFIG \
      MAKEFLAGS MAKELEVEL MFLAGS MAKEOVERRIDES MAKE_TERMOUT MAKE_TERMERR GNUMAKEFLAGS
# Scratch space. Rules (CLAUDE.md): never /tmp (RAM tmpfs); never a per-agent default path; never rm -rf a path we did
# not create. So: ONE private directory $AX_TMP made with mktemp -d under ${AX_TEST_TMP:-$HOME/.cache/axiovarn}, a marker
# file inside it, and every sandbox/extra dir is a direct child made by ax_mktemp_into (which drops a marker too).
# Cleanup removes only paths that pass ax_owned_check; anything else aborts loudly (exit 1) and is NOT removed.
ax_die() { echo "lib.sh: $*" >&2; exit 99; }
AX_MARK=.axmake-sandbox
AX_BASE=${AX_TEST_TMP:-$HOME/.cache/axiovarn}
case $AX_BASE in /*) ;; *) ax_die "AX_TEST_TMP must be an absolute path, got '$AX_BASE'";; esac
mkdir -p -- "$AX_BASE" || ax_die "cannot create $AX_BASE"
AX_BASE=$(cd -P -- "$AX_BASE" && pwd -P) || ax_die "cannot resolve $AX_BASE"
case $AX_BASE in /|/tmp|/tmp/*|/dev/shm|/dev/shm/*|/run/user/*|"$HOME"|/home) ax_die "refusing scratch base '$AX_BASE' (RAM tmpfs or too broad); set AX_TEST_TMP to a dir under ~/.cache";; esac
AX_TMP=$(mktemp -d -- "$AX_BASE/axmake.XXXXXX") || ax_die "mktemp -d failed under $AX_BASE"
: > "$AX_TMP/$AX_MARK" || ax_die "cannot write marker in $AX_TMP"
AX_EXTRA_CLEAN=()    # extra dirs to remove at exit; append with: AX_EXTRA_CLEAN+=("$dir"); each must be a marked child of $AX_TMP

# ax_mktemp_into VAR PREFIX: private marked dir under $AX_TMP, path stored in VAR (no subshell, so it is tracked).
ax_mktemp_into() { local _d; _d=$(mktemp -d -- "$AX_TMP/$2.XXXXXX") || ax_die "mktemp failed"; : > "$_d/$AX_MARK"; printf -v "$1" %s "$_d"; AX_EXTRA_CLEAN+=("$_d"); }

# ax_owned_check PATH [PARENT]: 0 only if PATH is a non-empty absolute path that is a real (non-symlink) directory,
# a DIRECT child of PARENT (default $AX_TMP), is not / or $HOME, and holds our marker file.
ax_owned_check() {
  local p=$1 par=${2:-$AX_TMP}
  [ -n "$p" ] && [ -n "$par" ] || return 1
  case $p in /*) ;; *) return 1;; esac
  case $p in /|"$HOME"|"$HOME"/) return 1;; esac
  case $p in */../*|*/..|*/./*|*/.) return 1;; esac
  [ "$(dirname -- "$p")" = "$par" ] || return 1
  [ -d "$p" ] && [ ! -L "$p" ] && [ -f "$p/$AX_MARK" ] && [ ! -L "$p/$AX_MARK" ]
}
ax_cleanup() {
  local bad=0 p lst=()
  [ "${SB_BASE+set}" = set ] && lst+=("$SB_BASE")          # set-but-empty is a corrupted value too: refused below
  [ "${#AX_EXTRA_CLEAN[@]}" -gt 0 ] && lst+=("${AX_EXTRA_CLEAN[@]}")
  for p in ${lst[@]+"${lst[@]}"}; do
    if ax_owned_check "$p"; then rm -rf -- "$p"
    elif [ -z "$p" ] || [ "${p#/}" = "$p" ] || [ -e "$p" ] || [ -L "$p" ]; then   # empty, relative, or really there
      echo "lib.sh: REFUSING to remove '$p': not a marked direct child of $AX_TMP" >&2; bad=1
    fi
  done
  # the private base itself: same checks against AX_BASE
  if ax_owned_check "$AX_TMP" "$AX_BASE"; then rm -rf -- "$AX_TMP"; else echo "lib.sh: REFUSING to remove private base '$AX_TMP'" >&2; bad=1; fi
  [ "$bad" -eq 0 ] || exit 1
  return 0
}
trap ax_cleanup EXIT; trap 'exit 130' INT; trap 'exit 143' TERM
T_PASS=0; T_FAIL=0

pass() { T_PASS=$((T_PASS+1)); echo "  ok   - $1"; }
fail() { T_FAIL=$((T_FAIL+1)); echo "  FAIL - $1"; [ -n "${2:-}" ] && printf '%s\n' "$2" | sed 's/^/         | /'; return 0; }

# assert_eq NAME EXPECTED ACTUAL
assert_eq() { if [ "$2" = "$3" ]; then pass "$1"; else fail "$1" "expected: $2
actual:   $3"; fi; }
# assert_rc_zero NAME RC / assert_rc_nonzero NAME RC
assert_rc_zero() { [ "$2" -eq 0 ] && pass "$1" || fail "$1" "exit code was $2, wanted 0"; }
assert_rc_nonzero() { [ "$2" -ne 0 ] && pass "$1" || fail "$1" "exit code was 0, wanted non-zero"; }
# assert_contains NAME HAYSTACK NEEDLE (fixed string)
assert_contains() { case $2 in *"$3"*) pass "$1";; *) fail "$1" "missing '$3' in output:
$2";; esac; }
assert_not_contains() { case $2 in *"$3"*) fail "$1" "unexpected '$3' in output:
$2";; *) pass "$1";; esac; }

# new_sandbox: creates $SB with the real Makefile + make/, stubs for the delegates, empty $LOG.
# new_sandbox [SUBPATH]: SUBPATH (e.g. .worktrees/.git-like/sb) puts the sandbox in a nested path.
new_sandbox() {
  # every sandbox is tracked in AX_EXTRA_CLEAN by ax_mktemp_into (test_guards makes a 2nd one: do not leak the 1st)
  ax_mktemp_into SB_BASE axmaketest
  SB=$SB_BASE${1:+/$1}; mkdir -p "$SB"
  LOG=$SB/stub.log; : > "$LOG"
  if [ ! -f "$AX_ROOT/Makefile" ]; then
    fail "top-level Makefile exists at $AX_ROOT/Makefile (owner L02-W01)"; return 1
  fi
  cp "$AX_ROOT/Makefile" "$SB/"
  [ -d "$AX_ROOT/make" ] && cp -r "$AX_ROOT/make" "$SB/make"
  mkdir -p "$SB/scripts" "$SB/tests/boot"
  make_stub "$SB/scripts/mkiso.sh" mkiso mkiso
  make_stub "$SB/scripts/run-qemu.sh" run-qemu run_qemu
  make_stub "$SB/tests/boot/axv-test" axv-test axv_test
  # The real Makefile makes iso/run/debug/test depend on $(KERNEL) and `version`: stub those (L06/L10 own the real ones).
  mkdir -p "$SB/kernel"
  # The stub also records the compile flags it would use (user CFLAGS + a kernel flag + AX_CONFIG_CFLAGS) in <builddir>/cflags.log.
  printf '%s\n' 'AX_STUB_CC_LINE = $(CFLAGS) -DKERNEL_STUB $(AX_CONFIG_CFLAGS)' '$(KERNEL):' '	@mkdir -p $(dir $@) && echo stub-kernel > $@ && echo "$(AX_STUB_CC_LINE)" >> $(dir $@)cflags.log' > "$SB/kernel/Makefile.inc"
  # Like the real version.sh (L02-W10): rewrite version.h ONLY when its content changed, so an unchanged tree is a no-op.
  cat > "$SB/scripts/version.sh" <<'VER'
#!/bin/sh
d="$BUILD/generated/ax"; mkdir -p "$d"
echo '#define AX_VERSION "stub"' > "$d/version.h.tmp"
if cmp -s "$d/version.h.tmp" "$d/version.h"; then rm -f "$d/version.h.tmp"; else mv "$d/version.h.tmp" "$d/version.h"; fi
VER
  chmod +x "$SB/scripts/version.sh"
  cat > "$SB/scripts/genconfig.py" <<'GEN'
import sys
a = sys.argv
mk = a[a.index('--mk') + 1]; hdr = a[a.index('--header') + 1]
import os
for p, t in ((mk, 'CONFIG_STUB=y\n'), (hdr, '#define CONFIG_STUB 1\n')):
    os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, 'w').write(t)
GEN
  echo 'CONFIG_STUB=y' > "$SB/.config"
  echo 'int main(void){return 0;}' > "$SB/keep_source.c"
}
# make_stub PATH NAME VARNAME: exit code from STUB_RC_<VARNAME> if set, else STUB_RC.
# (old doc:) logs "NAME args | env" (one atomic line), sleeps $STUB_SLEEP, exits $STUB_RC (default 0).
make_stub() {
  cat > "$1" <<STUB
#!/bin/sh
printf '%s args=[%s] AXV_ISO=%s AXV_BUILD=%s AXV_CONFIG=%s ISO=%s KERNEL=%s BUILD=%s LIMINE_DIR=%s LIMINE_CONF=%s\n' \
  "$2" "\$*" "\$AXV_ISO" "\$AXV_BUILD" "\$AXV_CONFIG" "\$ISO" "\$KERNEL" "\$BUILD" "\$LIMINE_DIR" "\$LIMINE_CONF" >> "\$STUB_LOG"
[ -n "\$STUB_SLEEP" ] && sleep "\$STUB_SLEEP"
[ -n "\$STUB_MAKE_ISO" ] && [ "$2" = mkiso ] && { mkdir -p "\$(dirname "\$ISO")"; : > "\$ISO"; }
exit \${STUB_RC_$3:-\${STUB_RC:-0}}
STUB
  chmod +x "$1"
}
# mk ARGS...: run real make in the sandbox; sets OUT (stdout+stderr) and RC.
mk() { OUT=$(cd "$SB" && STUB_LOG=$LOG make "$@" 2>&1); RC=$?; }
# run_mk_env VAR=VAL ... -- make ARGS: same with extra env
mk_env() { local envs=(); while [ "$1" != "--" ]; do envs+=("$1"); shift; done; shift
  OUT=$(cd "$SB" && env STUB_LOG=$LOG "${envs[@]}" make "$@" 2>&1); RC=$?; }
calls() { grep -c "^$1 " "$LOG"; }
finish() { echo "  -- $T_PASS passed, $T_FAIL failed"; [ "$T_FAIL" -eq 0 ]; }

# rm_safety_scan: lists lines in AX_ROOT/Makefile and AX_ROOT/make/*.mk that delete things in a way our shim `rm`
# (which only intercepts a command literally named rm) would NOT intercept. Empty output = safe. Comment lines skipped.
rm_safety_scan() {
  local f; for f in "$AX_ROOT/Makefile" "$AX_ROOT"/make/*.mk; do
    [ -f "$f" ] || continue
    grep -nE '(/bin/rm|/usr/bin/rm|\$[({]RM[)}]|(^|[^[:alnum:]_-])RM[[:space:]]*[:?]?=|-delete([^[:alnum:]_]|$)|-exec[[:space:]]+(/[^ ]*/)?rm|(^|[[:space:];&|(`])(unlink|shred|rmdir|rsync|truncate)[[:space:]]|git[[:space:]]+clean|command[[:space:]]+rm|\\rm[[:space:]]|python3?[[:space:]]+-c|perl[[:space:]]+-e)' "$f" \
      | grep -vE '^[0-9]+:[[:space:]]*#' | sed "s|^|$(basename "$f"):|"
  done
}
