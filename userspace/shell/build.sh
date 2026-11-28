#!/bin/sh
# SPDX-License-Identifier: MIT
# Build dash static against W03's musl sysroot with clang. Host only, no network (run fetch.sh first).
# Usage: build.sh   Env: BUILD (default build), SYSROOT (default $BUILD/userspace/musl/sysroot), CC (default clang)
# Scratch: the dash source is extracted into a private mktemp -d created under $BUILD/userspace/shell by this
# script and removed on EXIT/INT/TERM. The script never deletes a path it did not create. Do not point BUILD at
# /tmp (RAM-backed); use a dir under ~/.cache/axiovarn/.
# After a run, report: grep -n mksignames "$BUILD/userspace/shell/make.log" ; nm/strings on the output binary.
# Objects/output in $BUILD/userspace/shell/. Output: sh and dash (identical copies, static, stripped).
#
# Review notes (read against dash 0.5.12 sources and W03's userspace/musl/build.sh; NOT yet run):
# - Sysroot layout (W03 build.sh): $BUILD/userspace/musl/sysroot/{lib,include} with libc.a, crt1.o, crti.o, crtn.o.
#   Our default SYSROOT matches that path.
# - Generated sources (builtins.c nodes.c syntax.c init.c token*.h) come from helper programs
#   mkbuiltins/mknodes/mksyntax/mkinit. They must be built with the HOST compiler, not the musl wrapper. dash's
#   configure.ac sets CC_FOR_BUILD=${CC_FOR_BUILD-cc} only when cross_compiling=yes, so we pass --build and --host
#   with different triplets (forces cross_compiling=yes) and CC_FOR_BUILD=cc. If cross_compiling were "no",
#   CC_FOR_BUILD would become our musl wrapper; static musl binaries still run on the host, so it would work, but
#   check configure.log ("checking for build system compiler") to confirm.
# - Because cross_compiling=yes, configure does not run test programs; check config.h/configure.log for
#   surprises (e.g. HAVE_* guessed wrongly) after the first real run.
# - Makefile.am CLEANFILES lists signames.c; irrelevant here since src/ is re-extracted every build.
# - Wrapper cc uses -nostdinc with clang's resource dir for stddef.h/stdarg.h; if clang's resource dir is
#   missing those headers the compile step fails early and loudly.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
BUILD=${BUILD:-$root/build}; case $BUILD in /*) ;; *) BUILD=$(pwd)/$BUILD ;; esac
SYSROOT=${SYSROOT:-$BUILD/userspace/musl/sysroot}
CC=${CC:-clang}
b=$BUILD/userspace/shell
tarball=$BUILD/shell/dl/dash-0.5.12.tar.gz
[ -s "$SYSROOT/lib/libc.a" ] || { echo "no musl sysroot at $SYSROOT (build userspace/musl first)" >&2; exit 2; }
[ -s "$tarball" ] || { echo "run fetch.sh first" >&2; exit 2; }
res=$($CC --print-resource-dir)
mkdir -p "$b"
work=$(mktemp -d "$b/work.XXXXXX")   # private, created by us
trap 'rm -rf -- "$work"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
mkdir "$work/src"
# Compiler wrapper: static musl, no host headers/libs.
cat > "$work/cc" <<WRAP
#!/bin/sh
T="--target=x86_64-unknown-linux-musl -nostdinc -isystem $res/include -isystem $SYSROOT/include"
for a in "\$@"; do case \$a in -c|-E|-S) exec $CC \$T "\$@";; esac; done
exec $CC \$T -static -nostdlib $SYSROOT/lib/crt1.o $SYSROOT/lib/crti.o "\$@" -L$SYSROOT/lib -lc $SYSROOT/lib/crtn.o
WRAP
chmod +x "$work/cc"
tar -xzf "$tarball" -C "$work/src" --strip-components=1
# Avoid running Bash's GPL mksignames at build time (W04 licensing note): use our hand-written signames.c.
cp "$here/signames.c" "$work/src/src/signames.c"
sed -i '/^signames\.c: mksignames$/,+1d' "$work/src/src/Makefile.in"
for p in "$here"/patches/*.patch; do [ -e "$p" ] && patch -d "$work/src" -p1 < "$p"; done
cd "$work/src"
CC="$work/cc" CC_FOR_BUILD=cc CFLAGS="-Os" ./configure --build=x86_64-pc-linux-gnu \
  --host=x86_64-linux-musl --without-libedit >"$b/configure.log" 2>&1 || { tail -20 "$b/configure.log" >&2; exit 1; }
make -j"$(nproc)" >"$b/make.log" 2>&1 || { tail -30 "$b/make.log" >&2; exit 1; }
cp src/dash "$b/dash"; strip "$b/dash"; cp "$b/dash" "$b/sh"  # rootfs (W06) expects build/userspace/shell/sh
ls -l "$b/sh" "$b/dash"; file "$b/sh"
