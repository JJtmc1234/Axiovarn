# L02 STATE
Updated: 2026-11-29 (main 4ece4424)

T002 (Makefile + Kconfig): COMPLETED and merged.
T036 (release pipeline): merged in pieces, see below. Waiting for Archie's TODO.md status change.

In main (verified by L02 on Mother, QEMU only):
- `make release` and `make release-check` (make/release.mk), scripts/release.sh, scripts/release-manifest.py, scripts/release-check.sh, docs/REPRODUCIBLE.md. Reproducible via SOURCE_DATE_EPOCH (mkiso.sh normalises staged mtimes). release-check reported IDENTICAL.
- Release profile configs/release_defconfig (DEBUG off, PANIC_HARDENED on by Kconfig default). The release refuses unless config.mk and autoconf.h show DEBUG off and PANIC_HARDENED=y (b8e43a35).
- `make test CASE=...`, `make test-list`, `make all`, docs/BUILDING.md, docs/KNOWN-LIMITATIONS.md.
- tests/make/*: 27 files, `make check-make` passes. Nodump constructor (tests/common/ax_nodump.c) plus the nodump_report.sh wiring.

Queued with Archie: agent/L02-homepath-fix 05aee89d (fake home paths + tests/host/hygiene_lint/homepath.sh).

Open / waiting:
- L08: boot-smoke race and OVMF stall fix. After it lands W15 re-runs `make test` 10x and reports the flake rate.
- W07: dedicated `test-list` test (.config present, output exactly the case names, no files created).
- L15: SPDX branches for scripts/ and build files; re-run `make check-make` and `make test` after merging.
- L14: aarch64 make/aarch64.mk (design reviewed, nothing landed).
- L05/W14: t008 duplicate-symbol link issue; init nodump header.
Rules: scratch only under ~/.cache/axiovarn/<id>, QEMU headless, no core-dumping signals, noreply author, fake paths and values only, never `git stash`.
