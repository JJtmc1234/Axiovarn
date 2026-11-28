<!-- SPDX-License-Identifier: MIT -->
# userspace/rootfs: initramfs builder (T010, owner L05-W06)

`build.sh` turns `layout.manifest` into a cpio newc (`070701`) image. No root, no sudo, no
devices. Reproducible: sorted entries, uid/gid 0, mtime 0, so equal inputs give equal bytes.
Builder core `mkrootfs.py` and the first manifest and `etc-skel/` come from L05-W12.

    BUILD=build [OUT=file] [ALLOW_MISSING=1] [AXV_TEST_MODE=1] sh userspace/rootfs/build.sh
    sh userspace/rootfs/verify.sh <image>      # build.sh runs it for you; works standalone too

Default `OUT` is `$BUILD/userspace/rootfs.cpio` (what `userspace/Makefile.inc` expects).
Required inputs missing = build fails. `ALLOW_MISSING=1` builds a partial image with a WARNING.

## Verify (what it checks, what files it needs)
build.sh writes, next to the image, `<image>.manifest` (first line `# axv-rootfs-manifest mode=0|1`)
and `<image>.listing` (every packed entry with its source). `verify.sh <image>` uses exactly
those, so it can never compare an image with the manifest of another build or mode. It FAILS if:
the manifest or listing is missing (no fallback to layout.manifest), the mode header is missing,
AXV_TEST_MODE is set and disagrees with the manifest, the image's entry count or entry set
differs from the listing, any packed file differs from its source, or the number of files
compared differs from the listing's own count or from the regular files in the image. It always
prints how many files it compared and against which listing and manifest. Negative controls
(flipped byte in /bin/toybox, mode mismatch, extra unlisted file, missing manifest) were run on
the host and all fail as intended.

## Producers (paths are the contract; set by L05)
| Image path | Source | Producer |
|---|---|---|
| /sbin/init | build/userspace/init/init | W08 |
| /bin/sh | build/userspace/shell/sh | W05 |
| /bin/toybox, and /bin/{ls,cat,echo,mkdir} symlinks to it | build/userspace/tools/toybox | W06 |
| /bin/ps | build/userspace/tools/ps (axps, native syscall 4096) | W06 |
| /tests/* incl. axv-run-tests | build/userspace/tests/* (W07's place.sh) | W07 |
| /etc/{os-release,passwd,group,shells,motd} | userspace/rootfs/etc-skel/ | W06 |
| /usr/share/licenses/* | userspace/rootfs/notices/ | W06 |

## Known limitations
- **Symlinks in the image:** /bin/ls, cat, echo and mkdir are symlinks to the single multicall
  /bin/toybox (cpio S_IFLNK entries, target in the data). DEPENDENCY: the kernel's cpio loader
  must handle symlink entries; L07 confirmed agent/L07-W09 does (not tested by me). If a loader
  cannot, switch the four `sym` lines in layout.manifest back to `optfile` copies (4 x 116 KB).
  Host extraction with `cpio` as a normal user creates them correctly; verify.sh checks each.
- `/dev/console` is a char node 5:1 (placeholder numbering).
- `ps` needs the kernel side of `ax_procinfo` (4096); until then it prints an ENOSYS message.

## Test mode
`AXV_TEST_MODE=1` adds an empty `/etc/axv-test-mode`. W08's init test mode keys on it and runs
`/tests/axv-run-tests`. `verify.sh` requires the marker (and the runner) in test mode and
fails if the marker appears in a normal image.

## Notices
`notices/gen-notices.py` regenerates the license texts from the pinned upstream tarballs
(see `notices/NOTICES` for review status; there has been no legal review).

## Status
Earlier verify runs used a STUB /bin/sh (a copy of /usr/bin/true). Since W05's dash landed
(agent/L05-W05-merge 4a6caa5) the image is verified with the REAL shell: dash 0.5.12, static
musl, 182976 bytes, sha256 4f26be5c581c8c5e439c93b1dccc51936f33ecca225688720ac647e574c5abcc,
which I rebuilt from the pinned tarball in a scratch dir and which matches W05's hash.
Both AXV_TEST_MODE=0 (18 files compared) and =1 (19) pass verify. The shell itself was only
run on the host (`sh -c` with a loop, command substitution, case); it was never run on Axiovarn.

HOST-TESTED (build, listing, extraction, content cmp, negative tests, runner extracted from
the image runs on the host). NOT QEMU-TESTED: no kernel loads an initramfs yet.
