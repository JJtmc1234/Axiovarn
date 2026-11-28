# L06-W14 STATE
- Branch: agent/L06-W14 (merged main; project is Axiovarn)
- Status: STANDBY per L06. Follow-up task: BIOS vs UEFI boot test matrix (same ISO on both paths, real serial logs). Starts once W01-W07 produce a bootable ISO (T001).
- Comms: L06 and L06 siblings only.

## Prep notes: booting the BIOS path in QEMU on this host
Host: qemu-system-x86_64 11.1.2, /dev/kvm present, xorriso and limine in /usr/bin, Limine files in /usr/share/limine (limine-bios-cd.bin, limine-uefi-cd.bin, BOOTX64.EFI).

BIOS = QEMU's default firmware (SeaBIOS, /usr/share/qemu/bios-256k.bin). Do NOT pass -bios or pflash:
  qemu-system-x86_64 -enable-kvm -machine q35 -m 256 -cdrom build/axiovarn.iso -boot d \
      -display none -serial file:LOG -no-reboot
UEFI = same line plus OVMF pflash (VARS copied to a temp file, never the system copy):
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/edk2/x64/OVMF_CODE.4m.fd \
  -drive if=pflash,format=raw,file=TMP/OVMF_VARS.4m.fd   (copy of /usr/share/edk2/x64/OVMF_VARS.4m.fd)
Notes:
- Verified on this host (BIOS path, KVM, q35, serial to file): Alpine ISO from ~/ISOs booted under SeaBIOS and wrote its serial login banner to the log. Kernel serial from the Axiovarn ISO not yet tested; no ISO exists yet.
- The ISO is attached read-only as CD, so no physical disks are involved. Add `-boot d` so BIOS does not fall through to an empty hard disk.
- Limine's BIOS boot needs the ISO built with limine-bios-cd.bin (eltorito) and `limine bios-install` on the image; UEFI needs limine-uefi-cd.bin / BOOTX64.EFI. Matrix test must confirm which path actually ran: SeaBIOS prints nothing to serial by default, OVMF does not either, so plan is to tell them apart via QEMU `-debugcon file:` or a Limine serial log (`serial: yes` in limine.conf) and the kernel's own boot-info (BIOS vs UEFI firmware type from Limine request) once available.
- Do not write logs under /tmp directly; $TMPDIR is unset in some shells.
