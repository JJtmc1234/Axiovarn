# userspace/rootfs: initramfs builder (T010, owner L05-W06)

`build.sh` turns `layout.manifest` into a cpio newc (`070701`) image. No root, no sudo, no
devices. Reproducible: sorted entries, uid/gid 0, mtime 0, so equal inputs give equal bytes.
Builder core `mkrootfs.py` and the first manifest and `etc-skel/` come from L05-W12.

    BUILD=build [OUT=file] [ALLOW_MISSING=1] [AXV_TEST_MODE=1] sh userspace/rootfs/build.sh
    sh userspace/rootfs/verify.sh <image> [repo-root] [manifest]      # build.sh runs it for you

Default `OUT` is `$BUILD/userspace/rootfs.cpio` (what `userspace/Makefile.inc` expects).
Required inputs missing = build fails. `ALLOW_MISSING=1` builds a partial image with a WARNING.

## Producers (paths are the contract; set by L05)
| Image path | Source | Producer |
|---|---|---|
| /sbin/init | build/userspace/init/init | W08 |
| /bin/sh | build/userspace/shell/sh | W05 |
| /bin/ls /bin/cat /bin/echo /bin/mkdir | build/userspace/tools/<name> (toybox multicall) | W06 |
| /bin/ps | build/userspace/tools/ps (axps, native syscall 4096) | W06 |
| /tests/* incl. axv-run-tests | build/userspace/tests/* (W07's place.sh) | W07 |
| /etc/{os-release,passwd,group,shells,motd} | userspace/rootfs/etc-skel/ | W06 |
| /usr/share/licenses/* | userspace/rootfs/notices/ | W06 |

## Known limitations
- **/bin/ls, cat, echo and mkdir are four separate copies of the same 116 KB toybox binary** in
  the image, because the manifest's `optfile`/`glob` entries only take regular files. When
  the kernel's cpio loader handles symlink entries (`sym` is supported by the builder), they
  should become symlinks to /bin/toybox. Open question to L07: will their loader handle `sym`?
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
**verify results so far used a STUB /bin/sh** (a copy of /usr/bin/true) because W05's dash was
not built when they were run. They prove the packing, layout, notices and content copy, not
that a shell works. The manifest already takes /bin/sh from build/userspace/shell/sh, so when
W05 delivers dash there, build.sh needs no change: rerun it in both AXV_TEST_MODE values and
update this paragraph with the result.

HOST-TESTED (build, listing, extraction, content cmp, negative tests, runner extracted from
the image runs on the host). NOT QEMU-TESTED: no kernel loads an initramfs yet.
