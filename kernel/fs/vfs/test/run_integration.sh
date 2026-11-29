#!/bin/sh
# SPDX-License-Identifier: MIT
# Merged-tree integration test: VFS + tmpfs + FAT32 + file-backed device. Image is a plain temp file.
set -e
cd "$(dirname "$0")/../../../.."          # repo root
for d in vfs tmpfs fat32 blockdev; do [ -d kernel/fs/$d ] || { echo "missing kernel/fs/$d: needs a merged tree"; exit 2; }; done
# scratch under the cache dir (override with AXIOVARN_SCRATCH), one private mktemp subdir, removed on exit; never /tmp
base=${AXIOVARN_SCRATCH:-${XDG_CACHE_HOME:-$HOME/.cache}/axiovarn/fs-tests}
mkdir -p "$base"
T=$(mktemp -d -p "$base" vfsinteg.XXXXXX) || exit 2
case $T in "$base"/vfsinteg.*) trap 'rm -rf "$T"' EXIT ;; *) echo "unexpected scratch dir $T"; exit 2 ;; esac
mkdir -p "$T/src/subdir"; printf 'hello world\n' > "$T/src/hello.txt"; printf 'nested\n' > "$T/src/subdir/nested.txt"
for i in 1 2 3 4 5; do echo $i > "$T/src/f$i.txt"; done
truncate -s 64M "$T/img"; mkfs.vfat -F 32 -S 512 -s 1 "$T/img" >/dev/null; mcopy -s -i "$T/img" "$T"/src/* ::/
F=kernel/fs
AXI=${REPO:+$REPO/}kernel/include      # REPO: tree holding L06's ax/*.h (default: this repo)
cc -std=gnu11 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I $AXI -I $F/include -I $F/blockdev/include -I $F/tmpfs -I $F/fat32 \
   $F/vfs/test/test_integration.c $F/vfs/*.c $F/tmpfs/tmpfs.c $F/tmpfs/tmpfs_vfs.c $F/fat32/*.c \
   $F/blockdev/ax_blockdev.c $F/blockdev/ax_ramdisk.c $F/blockdev/ax_bcache.c $F/blockdev/host/axfs_filedev.c $F/test/test_nodump.c -o "$T/it"
cp "$T/img" "$T/img_rw"                     # second, writable copy (a plain file; the filedev refuses /dev paths)
"$T/it" "$T/img" "$T/img_rw"
if command -v fsck.vfat >/dev/null; then fsck.vfat -n "$T/img_rw" && echo "fsck.vfat -n on the written image: clean"; else echo "fsck.vfat not installed: image not checked"; fi
