# L02-W05 HANDOFF

T002 genconfig. CLI (matches W01's Makefile): python3 scripts/genconfig.py --config .config --mk build/config.mk --header build/generated/ax/autoconf.h [--check] [--force]
Writes an output only if its content changed (mtimes stable); atomic writes. Exit 0 ok, 1 --check stale, 2 missing/invalid .config.
No stamp file (dropped). Open: W03 to confirm .config format ("is not set" vs =n; escapes). Not run: real Makefile integration.
