# L02-W10 HANDOFF (T002 version stamp)
Files: scripts/version.sh only. Header: build/generated/ax/version.h (macros: AX_VERSION_BASE/DEV, AX_VERSION, AX_GIT_COMMIT/SHORT/DIRTY, AX_CONFIG_HASH, AX_BUILD_EPOCH/DATE).
Version = ${AX_VERSION_BASE:-0.0.1}-dev.N+g<sha>[-dirty]; N = git commit count in HEAD, override AX_DEV_N.
Config hash = sha256 of sorted CONFIG_ option lines of $BUILD/config.mk (-m / AX_CONFIG_MK) if present, else of .config (-c / CONFIG; also "# CONFIG_X is not set" lines), else "none". Comments, blanks and order do not count (W13 m8). Dirty ignores build/, agents/, .config, .config.old.
Date: SOURCE_DATE_EPOCH, else HEAD commit time (also when dirty), else 0 outside git. Wall-clock is never used.
Header is only rewritten when content changes (no spurious rebuilds).
Verified by running: --print, --string, header compile with cc -Wall -Wextra, SOURCE_DATE_EPOCH reproducibility (byte-identical), AX_DEV_N/BASE overrides, config hash vs sha256sum, bad-arg exit 2.
Not verified: macOS/BSD date fallback; running under the real Makefile (W01/W05 integrate).
Review fixes (W13 M1,M2,m1-m3) applied in 4fa57d4: header stable on dirty trees; BUILD resolved against repo root (-o/-c stay cwd-relative); SOURCE_DATE_EPOCH >12 digits is a clear error (rc 2). Not rerun: BSD date, real Makefile.
Integration for Makefile owners: build/generated/ax/version.h: FORCE-ish rule `scripts/version.sh` (safe to run every build), pass CONFIG=$(CONFIG) BUILD=$(BUILD).
Test: tests/make/test_version.sh (11 checks, fake data in temp dirs, all passing; shellcheck info-level SC2015 only). Not yet in a merged tests/make/run.sh: it matches test_*.sh so it will be picked up.
