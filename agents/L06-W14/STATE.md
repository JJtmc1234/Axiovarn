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

## Draft: firmware-type line for the BIOS vs UEFI matrix (for L06 to route to W02/W06)
UNVERIFIED: no limine.h or protocol spec exists on this host or on agent/L06 yet. The values below are from my memory of the Limine boot protocol. W02 must check every ID and constant against the protocol spec / header they vendor, and I will re-check once limine.h lands.

Serial line (exact, one line, after the banner):
  Axiovarn firmware: BIOS
  Axiovarn firmware: UEFI64
  Axiovarn firmware: UEFI32      (not expected on this matrix)
  Axiovarn firmware: UNKNOWN     (response missing or unrecognised value; matrix treats this as FAIL)
Using UEFI64 rather than plain UEFI is deliberate: it is what the protocol distinguishes. Matrix accepts BIOS for the BIOS run and UEFI64 for the UEFI run, and fails if the line is absent or does not match the run.

Limine request (W02, boot.c / limine.h), per my recollection of the protocol:
- Request struct: id[4] = LIMINE_COMMON_MAGIC (0xc7b1dd30df4c8b88, 0x0a82e883a194f07b), 0x8c2f75d90bef28a8, 0x7045a4688eac00c3; revision (0); response pointer. Name: LIMINE_FIRMWARE_TYPE_REQUEST.
- Must be placed between the requests start/end markers like the other requests, volatile, in the .limine_requests section, with the base revision set.
- Response: revision, uint64 firmware_type.
- Values: LIMINE_FIRMWARE_TYPE_X86BIOS = 0, LIMINE_FIRMWARE_TYPE_EFI32 = 1, LIMINE_FIRMWARE_TYPE_EFI64 = 2 (SBI = 3 is for RISC-V, not relevant).
- Needs base revision 3 or newer? Not sure; W02 to confirm which revision introduced this request.

W06 (kmain, after the banner, using the serial driver or printk):
  if (!fw_req.response) print "Axiovarn firmware: UNKNOWN"
  else switch (response->firmware_type) { 0: "BIOS"; 1: "UEFI32"; 2: "UEFI64"; default: "UNKNOWN" }
Output must come from the real response; never hardcode it.

Matrix pass rule (my follow-up): run BIOS and UEFI with the same ISO, each log must contain `Axiovarn kernel booted` and the matching firmware line; the other run's firmware string must NOT appear. No debugcon.

## Matrix result (agent/L06 @67c5c75 merged, Limine 12.9.4, QEMU 11.1.2, q35, 256M)
Script: tests/boot/matrix.sh (RUNS=3). Same ISO build/axiovarn.iso on every cell. 12/12 PASS: BIOS and UEFI x KVM and TCG x 3 runs.
Each run: Limine line shows the expected firmware, the other firmware's line is absent, banner `Axiovarn kernel booted` present. Kernel does not print its own firmware line yet (column n/a, not tested).
Caveat: kernel halts after the banner so QEMU is killed by timeout (rc=124 is expected, not a failure).
