<!-- SPDX-License-Identifier: MIT -->
# Building Axiovarn

Everything runs on the host and boots only in QEMU. Nothing here touches a disk.

## Prerequisites

Run `make doctor`. It lists every missing host tool (clang, ld.lld, xorriso, limine and its data files, QEMU, OVMF, python3, GNU make 4.3 or newer) and exits non-zero if one is missing.

## One command from a clean tree

    make all

If there is no `.config`, this prints
`make all: no .config, using configs/x86_64_defconfig; run `make menuconfig` to change it`,
writes one from `configs/x86_64_defconfig`, then builds the ISO (`build/axiovarn.iso`). An existing `.config` is never overwritten. A plain `make` only prints help.

Another profile instead: `make qemu_defconfig` (also `vulcanus_defconfig`, `mother_defconfig`), then `make all`.

Goals that need a config (`iso`, `run`, `debug`, `test`, `test-iso`, the kernel file) fail with exit status 2 and the fix
(`no .config: run `make all` or `make qemu_defconfig``) when there is none. They create nothing.

## Run and test

    make run     boot the ISO in QEMU, headless; exit status 33 means the guest passed
    make test    boot tests (axv-test on a boot-test ISO in build/test)

`make help` lists all targets and variables (`BUILD=`, `CONFIG=`, `J=`, `V=1`, ...). `make check-make` tests the build system itself with stub tools.

## Releases

    make release          build, test and package a release
    make release-check    check that two clean builds are byte-identical

`make release` builds a clean normal ISO in `build/release-work`, runs the full test flow, then packages into `releases/<version>/` (`RELEASE_DIR`): the ISO, `SHA256SUMS`, `manifest.json` and `RELEASE-NOTES.md`. `releases/latest-good` (a symlink to the version) moves only when everything passed. `releases/` is outside `build/`, carries a `.axiovarn-releases` marker, and survives `make clean` and `make distclean`; delete it by hand. An existing release is never overwritten. `make release` needs `tests/boot/axv-test` (a smoke-only run is not a release test), and `CASE=` is refused because a release runs every case.

It refuses to run on a dirty tree unless `ALLOW_DIRTY=1`, and when HEAD is not on origin/main unless `ALLOW_UNPUSHED=1`. It never runs `git fetch` or `git push`. `RELEASE_DIR` must not be inside `build/`, `.git` or `.worktrees`; a non-empty directory without the marker is refused.

`make release-check` does two clean builds in `build/release-check` with the same `SOURCE_DATE_EPOCH` and compares the kernel and ISO sha256. Without a value, `SOURCE_DATE_EPOCH` is the HEAD commit time (`scripts/version.sh --epoch`), never the wall clock.

Every `make release` leaves its work directory `build/release-work.<random>` (tens of MB), and every `make release-check` its `build/release-check/run.<random>`, in `build/` until `make clean`; `releases/` is never touched by clean.
