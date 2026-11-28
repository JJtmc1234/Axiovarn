#!/bin/sh
# SPDX-License-Identifier: MIT
# userspace/musl/build.sh  (owner L05-W03)
# Build static musl libc.a + crt files, host-only, no network (fetch is W02's job).
#
# Usage: userspace/musl/build.sh [--clean]
# Env (all optional):
#   MUSL_SRC  extracted (and patched) musl source dir. Default: $BUILD/userspace/musl/src
#             (where W02's fetch script is expected to leave it). Never modified.
#   BUILD     output root, default build
#   CC        default clang (see TOOLCHAIN.md). CC=gcc also works.
#   AR/RANLIB default llvm-ar/llvm-ranlib when CC is clang, else ar/ranlib
#   J         parallel jobs, default min(nproc, 8)
# Output (in $BUILD/userspace/musl/sysroot): lib/libc.a lib/crt1.o lib/crti.o lib/crtn.o
#   lib/Scrt1.o lib/rcrt1.o, include/ (musl headers), and an ownership marker .axv-owner.
#   The build log is kept in $BUILD/userspace/musl/build.log.
#
# Hygiene: this script only ever deletes directories it created itself with mktemp
# (object dir, staging dir, trash dir), all inside $BUILD/userspace/musl, removed on
# EXIT/INT/TERM. A pre-existing sysroot is replaced only if it carries the .axv-owner
# marker this script wrote; otherwise the script refuses and touches nothing.
set -eu

ARCH=${ARCH:-x86_64}
BUILD=${BUILD:-build}
CC=${CC:-clang}
J=${J:-$(n=$(nproc 2>/dev/null || echo 1); [ "$n" -gt 8 ] && n=8; echo "$n")}
case $BUILD in /*) ;; *) BUILD=$(pwd)/$BUILD ;; esac
ROOT=$BUILD/userspace/musl
MUSL_SRC=${MUSL_SRC:-$ROOT/src}
SYSROOT=$ROOT/sysroot
OWNER_TAG="axiovarn-userspace-musl-build.sh v1"   # first line of $SYSROOT/.axv-owner

OBJ= STAGE= TRASH=
die() { echo "build.sh: error: $*" >&2; exit 1; }
cleanup() {
  # Only paths created by mktemp in this run; never a caller path.
  cd / 2>/dev/null || true
  for d in "$OBJ" "$STAGE" "$TRASH"; do
    if [ -n "$d" ] && [ -d "$d" ]; then rm -rf -- "$d"; fi
  done
  return 0
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

# True if $1 does not exist, or is a real directory carrying our marker.
sysroot_ours() {
  [ ! -e "$1" ] && [ ! -L "$1" ] && return 0
  [ -d "$1" ] && [ ! -L "$1" ] && [ -f "$1/.axv-owner" ] && [ ! -L "$1/.axv-owner" ] \
    && [ "$(head -n 1 "$1/.axv-owner")" = "$OWNER_TAG" ]
}
refuse() {
  die "$SYSROOT exists and was not created by this script (no valid $SYSROOT/.axv-owner). Refusing to touch it. Move it away, or set BUILD to a fresh directory."
}

if [ "${1:-}" = "--clean" ]; then
  sysroot_ours "$SYSROOT" || refuse
  if [ -e "$SYSROOT" ]; then
    mkdir -p "$ROOT"; TRASH=$(mktemp -d -p "$ROOT" trash.XXXXXX)
    mv "$SYSROOT" "$TRASH/old"
  fi
  exit 0
fi
[ "$ARCH" = x86_64 ] || die "only ARCH=x86_64 is supported (got $ARCH)"
[ -x "$MUSL_SRC/configure" ] || die "no musl source at $MUSL_SRC (run W02's fetch first, or set MUSL_SRC)"
command -v "$CC" >/dev/null || die "compiler $CC not found"

case $(basename "$CC") in
  clang*) : "${AR:=llvm-ar}" "${RANLIB:=llvm-ranlib}"; CFG_CC="$CC --target=x86_64-unknown-linux-musl" ;;
  *)      : "${AR:=ar}" "${RANLIB:=ranlib}"; CFG_CC="$CC" ;;
esac
command -v "$AR" >/dev/null || die "$AR not found"

# Fail early (before the ~2 minute build) if the destination is foreign.
sysroot_ours "$SYSROOT" || refuse

# Reproducibility: fixed timestamps in archives; host paths are remapped via -ffile-prefix-map.
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-0}

mkdir -p "$ROOT"
OBJ=$(mktemp -d -p "$ROOT" obj.XXXXXX)
STAGE=$(mktemp -d -p "$ROOT" stage.XXXXXX)
# mktemp makes the dir 0700; the stage dir becomes the sysroot, so give it the mode the
# caller's umask would have (as the old `mkdir -p` did). umask 077 still yields 0700.
chmod "$(printf '%o' $((0777 & ~$(umask))))" "$STAGE"
cd "$OBJ"
# Out-of-tree build: musl's configure supports running from another directory.
keeplog() { cp -f "$OBJ"/*.log "$ROOT/" 2>/dev/null || true; }
CC="$CFG_CC" AR="$AR" RANLIB="$RANLIB" CFLAGS="-O2 -g0 -ffile-prefix-map=$MUSL_SRC=musl -ffile-prefix-map=$OBJ=obj" \
  "$MUSL_SRC/configure" --target=x86_64 --prefix=/ --disable-shared --enable-static \
    --disable-wrapper >configure.log 2>&1 || { tail -20 configure.log >&2; keeplog; die "configure failed (log: $ROOT/configure.log)"; }
make -j"$J" >make.log 2>&1 || { tail -30 make.log >&2; keeplog; die "make failed (log: $ROOT/make.log)"; }
make DESTDIR="$STAGE" install >install.log 2>&1 || { tail -20 install.log >&2; keeplog; die "install failed (log: $ROOT/install.log)"; }
cat configure.log make.log install.log > "$ROOT/build.log" 2>/dev/null || true

for f in lib/libc.a lib/crt1.o lib/crti.o lib/crtn.o; do
  [ -s "$STAGE/$f" ] || die "missing output $STAGE/$f"
done
{ echo "$OWNER_TAG"; echo "musl=$(cat "$MUSL_SRC/VERSION" 2>/dev/null || echo unknown)"; echo "cc=$CFG_CC"; } > "$STAGE/.axv-owner"

# Swap into place. Re-check ownership right before touching the destination.
sysroot_ours "$SYSROOT" || refuse
if [ -e "$SYSROOT" ]; then
  TRASH=$(mktemp -d -p "$ROOT" trash.XXXXXX)
  mv "$SYSROOT" "$TRASH/old"
fi
mv "$STAGE" "$SYSROOT"
STAGE=
echo "musl: built $SYSROOT/lib/libc.a with $CFG_CC"
