# L02 HANDOFF
Build/release owner (Makefile, Kconfig, make/*.mk, scripts/release*.sh, tests/make/*).

Verify a change: `make check-make` (tests/make, 27 files), `make test` (builds the test ISO and runs tests/boot/axv-test, else banner smoke only), `sh tests/host/hygiene_lint/lint.sh` and `sh tests/host/hygiene_lint/homepath.sh`.
Release: `make release ALLOW_UNPUSHED=1` then `make release-check`. The release builds from configs/release_defconfig, never the user's .config. Output goes to releases/<version>/.
Pitfalls: make cannot return a delegate's exact exit code (a failing delegate gives make exit 2 plus "exited with status N"). An empty BOOT_TIMEOUT is unset before delegates. mkiso.sh is L06's file and needs the repo root as cwd (L06 is fixing it). Never run lint.sh --regen or edit its allowlist outside a merge round.
Next owner steps: see STATE.md "Open / waiting".
