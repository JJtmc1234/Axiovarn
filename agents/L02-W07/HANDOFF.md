# L02-W07 HANDOFF
Run: `make check-make` or `bash tests/make/run.sh`; `AX_ROOT=<dir containing Makefile and make/>` tests another tree.
Sandbox stubs: delegates, genconfig.py, version.sh, kernel/Makefile.inc. The dangerous-BUILD tests put a shim `rm` first on PATH so a missing guard cannot delete anything.
Open: W06 needs a BUILD/CONFIG guard in clean/distclean; then the 18 failing checks should pass.
