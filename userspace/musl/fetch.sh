#!/bin/sh
# SPDX-License-Identifier: MIT
# Fetch, verify, extract and patch the pinned musl release (owner L05-W02).
# Usage: fetch.sh        Env: BUILD (default build), VER (default: contents of VERSION; needs musl-$VER.sums), MUSL_SRC
# Source lands in $MUSL_SRC, default $BUILD/userspace/musl/src (what build.sh expects), patches/*.patch applied.
# Verifies sha256+sha512 (musl-$VER.sums) and the GPG signature when gpg exists. Tarball cache: $BUILD/userspace/musl/dl.
# Network is needed only the first time. Idempotent: re-running re-verifies and reuses a patched tree.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
VER=${VER:-$(cat "$here/VERSION")}
BUILD=${BUILD:-build}
case $BUILD in /*) ;; *) BUILD=$(pwd)/$BUILD ;; esac
root=$BUILD/userspace/musl
src=${MUSL_SRC:-$root/src}
mkdir -p "$root/dl"
# Hygiene: only directories created below by mktemp are ever removed, on EXIT/INT/TERM.
g= tmp= trash=
cleanup() { for d in "$g" "$tmp" "$trash"; do if [ -n "$d" ] && [ -d "$d" ]; then rm -rf -- "$d"; fi; done; return 0; }
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
tb=$root/dl/musl-$VER.tar.gz
sums=$here/musl-$VER.sums
want256=$(awk '$1=="SHA256"{print $2}' "$sums")
want512=$(awk '$1=="SHA512"{print $2}' "$sums")
fpr=$(awk '$1=="KEYFPR"{print $2}' "$sums")

verify() {
    [ -f "$tb" ] || return 1
    [ "$(sha256sum "$tb" | cut -d' ' -f1)" = "$want256" ] || return 1
    [ "$(sha512sum "$tb" | cut -d' ' -f1)" = "$want512" ] || return 1
}
if ! verify; then
    rm -f "$tb"
    curl -fsSL --retry 3 --max-time 300 -o "$tb" "https://musl.libc.org/releases/musl-$VER.tar.gz"
    verify || { echo "fetch.sh: CHECKSUM MISMATCH for $tb" >&2; rm -f "$tb"; exit 1; }
fi
echo "checksums OK (sha256, sha512)"

if command -v gpg >/dev/null 2>&1; then
    g=$(mktemp -d -p "$root" gpg.XXXXXX)
    GNUPGHOME=$g gpg --batch -q --import "$here/musl-signing-key.asc" 2>/dev/null
    st=$(GNUPGHOME=$g gpg --batch --status-fd 1 --verify "$here/musl-$VER.tar.gz.asc" "$tb" 2>/dev/null || true)
    echo "$st" | grep -q "^\[GNUPG:\] VALIDSIG .* $fpr\$" \
        && echo "gpg signature OK (key $fpr)" \
        || { echo "fetch.sh: GPG verification FAILED" >&2; exit 1; }
else
    echo "gpg not found: signature NOT checked (checksums only)" >&2
fi

stamp=$src/.axiovarn-fetched
pstate=$(cat "$here"/patches/*.patch 2>/dev/null | sha256sum | cut -d' ' -f1)
if [ "$(cat "$stamp" 2>/dev/null)" != "$VER $want256 $pstate" ]; then
    # Never delete a directory this script did not create: an existing non-empty $src is
    # replaced only if it carries a stamp from an earlier fetch.sh run.
    if [ -e "$src" ] || [ -L "$src" ]; then
        if [ -d "$src" ] && [ ! -L "$src" ] && [ -f "$src/.axiovarn-fetched" ]; then :
        elif [ -d "$src" ] && [ ! -L "$src" ] && [ -z "$(ls -A "$src")" ]; then :
        else echo "fetch.sh: $src exists and was not created by fetch.sh (no .axiovarn-fetched). Refusing to touch it; set MUSL_SRC to a fresh path." >&2; exit 1; fi
    fi
    parent=$(dirname "$src"); mkdir -p "$parent"
    tmp=$(mktemp -d -p "$parent" fetch.XXXXXX)
    chmod "$(printf '%o' $((0777 & ~$(umask))))" "$tmp"   # becomes $src: honour the caller's umask, not mktemp's 0700
    tar -xzf "$tb" -C "$tmp" --strip-components=1
    for p in "$here"/patches/*.patch; do
        [ -f "$p" ] || continue
        patch -d "$tmp" -p1 --no-backup-if-mismatch < "$p" || { echo "fetch.sh: patch $p failed" >&2; exit 1; }
        echo "applied $(basename "$p")"
    done
    echo "$VER $want256 $pstate" > "$tmp/.axiovarn-fetched"
    if [ -e "$src" ]; then trash=$(mktemp -d -p "$parent" trash.XXXXXX); mv "$src" "$trash/old"; fi
    mv "$tmp" "$src"; tmp=
fi
echo "musl $VER ready at $src"
