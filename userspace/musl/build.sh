#!/bin/sh
# SPDX-License-Identifier: MIT
# userspace/musl/build.sh  (owner L05-W03)
# Build static musl libc.a + crt files, host-only, no network (fetch is W02's job).
#
# Usage: userspace/musl/build.sh [--clean]
# Env (all optional):
#   MUSL_SRC  extracted (and patched) musl source dir. Default: $BUILD/userspace/musl/src
#             (where W02's fetch script is expected to leave it).
#   BUILD     output root, default build
#   CC        default clang (see TOOLCHAIN.md). CC=gcc also works.
#   AR/RANLIB default llvm-ar/llvm-ranlib when CC is clang, else ar/ranlib
#   J         parallel jobs, default min(nproc, 8)
# Output (in $BUILD/userspace/musl/sysroot): lib/libc.a lib/crt1.o lib/crti.o lib/crtn.o
#   lib/Scrt1.o lib/rcrt1.o, include/ (musl headers). Objects in $BUILD/userspace/musl/obj.
set -eu

ARCH=${ARCH:-x86_64}
BUILD=${BUILD:-build}
CC=${CC:-clang}
J=${J:-$(n=$(nproc 2>/dev/null || echo 1); [ "$n" -gt 8 ] && n=8; echo "$n")}
case $BUILD in /*) ;; *) BUILD=$(pwd)/$BUILD ;; esac
ROOT=$BUILD/userspace/musl
MUSL_SRC=${MUSL_SRC:-$ROOT/src}
OBJ=$ROOT/obj
SYSROOT=$ROOT/sysroot

die() { echo "build.sh: error: $*" >&2; exit 1; }

if [ "${1:-}" = "--clean" ]; then rm -rf -- "$OBJ" "$SYSROOT"; exit 0; fi
[ "$ARCH" = x86_64 ] || die "only ARCH=x86_64 is supported (got $ARCH)"
[ -x "$MUSL_SRC/configure" ] || die "no musl source at $MUSL_SRC (run W02's fetch first, or set MUSL_SRC)"
command -v "$CC" >/dev/null || die "compiler $CC not found"

case $(basename "$CC") in
  clang*) : "${AR:=llvm-ar}" "${RANLIB:=llvm-ranlib}"; CFG_CC="$CC --target=x86_64-unknown-linux-musl" ;;
  *)      : "${AR:=ar}" "${RANLIB:=ranlib}"; CFG_CC="$CC" ;;
esac
command -v "$AR" >/dev/null || die "$AR not found"

# Reproducibility: fixed timestamps in archives; host paths are remapped via -ffile-prefix-map.
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-0}

mkdir -p "$OBJ" "$SYSROOT"
cd "$OBJ"
# Out-of-tree build: musl's configure supports running from another directory.
if [ ! -f config.mak ]; then
  CC="$CFG_CC" AR="$AR" RANLIB="$RANLIB" CFLAGS="-O2 -g0 -ffile-prefix-map=$MUSL_SRC=musl -ffile-prefix-map=$OBJ=obj" \
    "$MUSL_SRC/configure" --target=x86_64 --prefix=/ --disable-shared --enable-static \
      --disable-wrapper >configure.log 2>&1 || { tail -20 configure.log >&2; die "configure failed (see $OBJ/configure.log)"; }
fi
make -j"$J" >make.log 2>&1 || { tail -30 make.log >&2; die "make failed (see $OBJ/make.log)"; }
rm -rf "$SYSROOT"; mkdir -p "$SYSROOT"
make DESTDIR="$SYSROOT" install >install.log 2>&1 || { tail -20 install.log >&2; die "install failed"; }

for f in lib/libc.a lib/crt1.o lib/crti.o lib/crtn.o; do
  [ -s "$SYSROOT/$f" ] || die "missing output $SYSROOT/$f"
done
echo "musl: built $SYSROOT/lib/libc.a with $CFG_CC"
