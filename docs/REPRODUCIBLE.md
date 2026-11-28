# Reproducible builds

`scripts/release-check.sh WORKDIR` builds the normal ISO twice, in `WORKDIR/A` and `WORKDIR/B`,
with the same `SOURCE_DATE_EPOCH` and the same config, and compares sha256 of `kernel.elf`, every
kernel object (`kobj/**/*.o`) and `axiovarn.iso`. Exit 0 identical, 1 different (report printed), 2 usage
or tool error. `SOURCE_DATE_EPOCH` defaults to the HEAD commit time, as in `scripts/version.sh`.

## Measured on main cc7178f8 (clang 23.1.3, ld.lld 23.1.3, xorriso 1.5.8, Limine 12.9.4)
Same epoch 1700000000, same config (`qemu_defconfig`), two different absolute build dirs:

| Item | Result |
|---|---|
| `kernel.elf` | identical (sha256 `4e6973af...e17e762`) |
| 286 files under `kobj/` | all 143 `.o` identical; the 143 `.d` dependency files differ (they list the build dir path, are not build outputs, and are skipped by the check) |
| `build/generated`, `config.mk` | identical |
| `axiovarn.iso` before the mkiso fix | different, 142 bytes (sectors 16, 18, 20, 22-25, 28-32, 1574 of 2048 bytes) |
| `axiovarn.iso` after the mkiso fix | identical, `cmp -l` 0 bytes |

## Known reasons for a difference
1. **Staged file mtimes (fixed).** `scripts/mkiso.sh` stages files with `cp`, which stamps the build time.
   xorriso copies that into the ISO 9660 directory records, the Rock Ridge entries and the HFS+ catalog.
   The volume dates were already correct (xorriso reads `SOURCE_DATE_EPOCH`). Fix: with `SOURCE_DATE_EPOCH`
   set, `mkiso.sh` touches everything under `ISO_ROOT` to that time. Without that fix, `release-check` reports
   differing bytes in the sectors listed above.
2. **`SOURCE_DATE_EPOCH` differs between the two builds.** `release-check.sh` exports one value to both, but a
   manual comparison with different values will differ in the version stamp and the ISO dates.
3. **Different toolchain or Limine files.** The ISO embeds Limine's `limine-bios.sys`, `limine-bios-cd.bin`,
   `limine-uefi-cd.bin` and `BOOTX64.EFI`. Different versions give different ISOs. Compare on the same host.
4. **Different config.** Any `.config` difference changes the kernel. `release-check` uses one config for both builds.
5. **Not measured yet:** different source checkout paths. Kernel objects were identical across two build dirs; the
   source tree was the same path in both. If `__FILE__` or debug info ever embeds the source path, add
   `-ffile-prefix-map=<src>=.` to the kernel `CFLAGS`.
