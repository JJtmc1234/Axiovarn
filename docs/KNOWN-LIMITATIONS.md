<!-- SPDX-License-Identifier: MIT -->
# Known limitations

Read by scripts/release.sh: every bullet below is copied into manifest.json and RELEASE-NOTES.md of
each release. Keep it honest; remove an entry only when the limitation is really gone and tested.

- Tested only in QEMU (UEFI/OVMF and BIOS/SeaBIOS, with KVM). There has been no testing on real hardware.
- Early development build. Only the behaviours exercised by the test cases listed in this release's manifest are verified; other kernel code may be untested, incomplete, or host-tested only.
- No installer. Do not install this build on a physical disk.
- No networking, no persistent storage and no graphical environment.
- x86-64 is the only architecture built and tested for release; AArch64 and i686 are experimental or design-only.
- The release has no signature. SHA256SUMS detects accidental corruption only, not tampering.
- Test results cover only the cases listed in the manifest. Cases that timed out or were not run are not counted as passes.
