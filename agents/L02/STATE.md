# L02 STATE
Updated: 2026-11-28

T002 (Makefile + Kconfig): MERGED to main (858b288 -> 7dfee08). Follow-up commit 41e39e7 (make test-iso) waits for Archie's boot check.

Verified on Mother (QEMU only): qemu_defconfig, make test rc 0 (smoke.sh banner fallback), make test-iso builds build/test/axiovarn.iso and it boots with exit 33 and AXV-TEST boot pass=7 fail=0, make check-make 14 files pass.
Open:
- W07: tests for W14's surviving mutants (modules, CFLAGS append, BUILD/CONFIG quote/space, DELETE_ON_ERROR, /bin/rm safety guard, anchor ISO check)
- W14: integration review of the real make flow (REVIEW-INTEGRATION.md)
- W01: `make help` line for test-iso
- W15: standing task: full make test flow (test ISO + axv-test) once tests/boot/axv-test lands (L08 branch held for leak fixes)
Rules: no big files in /tmp (use ~/.cache/axiovarn/<id>), no GUI windows, no disk serials/home paths/hostnames in commits.
