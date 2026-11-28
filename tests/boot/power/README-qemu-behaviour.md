<!-- SPDX-License-Identifier: MIT -->
# QEMU 11.1.2 behaviour observed for the T031 runners (q35, KVM, `-display none`, run.sh default args)

Observed with scratch guests that wrote the ports directly (not the T031 drivers); only QEMU's behaviour is claimed here.

| action | observed |
|---|---|
| guest writes 0x2000 (SLP_EN, SLP_TYP=0) to PM1a_CNT, q35 port 0x604 | QEMU exits by itself, status 0. The q35 DSDT `_S5_` is `Package(4){0,0,0,0}`, so S5 is SLP_TYP 0 here, NOT 5 (raw bytes `08 5f 53 35 5f 12 06 04 00 00 00 00`, see the FADT/_S5_ evidence); a driver must use the decoded value |
| same, with `-no-shutdown` | QEMU stays alive, VM stopped; QMP `query-status` = `{"status": "shutdown", "running": false}`; QMP `quit` ends it, status 0 |
| guest writes 0x06 to port 0xCF9 (reset), run.sh default has `-no-reboot` | QEMU exits by itself, status 0; the log has exactly one boot |
| same with a later `-action reboot=reset` (after run.sh's `-no-reboot`) | the later option wins: the guest resets and boots again (CMOS byte 0x40 survives the reset, counter 0 -> 1); the guest's second-boot shutdown ends the run with status 0 |
| QMP `system_powerdown` with PM1 PWRBTN_EN set (0x602 bit 8) | QMP returns `{"return": {}}`; the guest sees PM1a_STS (0x600) bit 8 (PWRBTN_STS) set; QEMU keeps running (it does not power off by itself, the guest decides) |
| no `system_powerdown` sent | PWRBTN_STS stays 0 in the 8 s control window |

Not checked: SCI delivery to the guest (a polling guest was used), `system_powerdown` with PWRBTN_EN clear, `-machine pc`.
xHCI at PCI level (real boot, plain ISO): `-device qemu-xhci -device usb-kbd,bus=xhci0.0` shows `00:02.0 1b36:000d class 0c0330`;
without the device no class 0c0330 function is present. Ports and device ids are driver output and were NOT observed (no driver yet).
