/* SPDX-License-Identifier: GPL-3.0-only */
/* ax/virtio_selftest.h - virtio-net QEMU selftest entry (T032, L11-W08).
 * Implemented in kernel/drivers/virtio/virtio_selftest.c, compiled only with -DAX_VIRTIO_SELFTEST=1 (wrap build,
 * tests/qemu/virtio-net.sh) or -DAX_VIRTIO_SELFTEST_HOOK=1 (kmain calls it). */
#ifndef AX_VIRTIO_SELFTEST_H
#define AX_VIRTIO_SELFTEST_H

/* Prints "AXV-TEST BEGIN virtio-net", one PASS/FAIL line per case and "AXV-TEST END virtio-net pass=N fail=M skip=K",
 * and returns the number of failed cases (0 = all passed). It does NOT exit or halt: the caller decides.
 * Call it after the mm bring-up and ax_pci_init(); needs a virtio-net device (QEMU: -device virtio-net-pci with a
 * user netdev, see tests/qemu/virtio-net.sh). Without the device it prints a FAIL "probe ENODEV" line, never a pass. */
int virtio_selftest(void);

#endif
