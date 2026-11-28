# L02-W10 HANDOFF (T002 version stamp)
Files: scripts/version.sh only. Header: build/generated/ax/version.h (macros: AX_VERSION_BASE/DEV, AX_VERSION, AX_GIT_COMMIT/SHORT/DIRTY, AX_CONFIG_HASH, AX_BUILD_EPOCH/DATE).
Version = ${AX_VERSION_BASE:-0.0.1}-dev.N+g<sha>[-dirty]; N = git commit count in HEAD, override AX_DEV_N.
Config hash = sha256 of $CONFIG (.config), "none" if absent. Dirty ignores build/ and agents/.
Date: SOURCE_DATE_EPOCH, else commit time if clean (deterministic), else now.
Header is only rewritten when content changes (no spurious rebuilds).
Verified by running: --print, --string, header compile with cc -Wall -Wextra, SOURCE_DATE_EPOCH reproducibility (byte-identical), AX_DEV_N/BASE overrides, config hash vs sha256sum, bad-arg exit 2.
Not verified: macOS/BSD date fallback; running under the real Makefile (W01/W05 integrate).
Caveat: when the tree is dirty and SOURCE_DATE_EPOCH is unset the date is "now", so the header changes every run and dependents rebuild. Set SOURCE_DATE_EPOCH to avoid.
Integration for Makefile owners: build/generated/ax/version.h: FORCE-ish rule `scripts/version.sh` (safe to run every build), pass CONFIG=$(CONFIG) BUILD=$(BUILD).
