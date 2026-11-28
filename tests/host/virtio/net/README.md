# tests/host/virtio/net: host tests of virtio_net.c (T032)
Owner: L11-W07. Evidence label: HOST-TESTED (not QEMU).
- Level: the driver is tested above the shared virtio layer. `mock_virtio.c` implements `ax_virtio_*` and
  `ax_vq_*` of `ax/virtio.h` (API v0.2) with FIFOs, plus `ax_poll_until_us` and `printk`. No ring bytes are
  involved, so this does NOT exercise `virtqueue.c`/`virtio_pci.c` (W04's `fake_vdev` ring device is for
  those). DMA is the real `kernel/mm/dma.c` on `tests/host/dma/fake_phys.c`, which gives the leak check
  (`fake_phys_free_pages() == baseline`).
- `sh tests/host/virtio/run-net.sh`: builds with ASan+UBSan, runs the suite, then runs 12 mutants of the driver
  (sed on a copy in the private scratch dir) that must each make the suite fail. A mutant whose pattern is not
  found prints SKIP, so after a driver rewrite check the mutant count in the summary.
- Re-check `mock_virtio.c` whenever `ax/virtio.h` changes.

## Real-ring layer (RING=1)
`RING=1 sh tests/host/virtio/run-net.sh` links the same suite with `-DMOCK_RING`: `ax_vq_*` are the REAL
`kernel/drivers/virtio/virtqueue.c` rings and the device is W04's `fake_vdev` (ring memory from fake_phys).
Only the transport (`ax_virtio_*`: probe, negotiate, cfg, reset, free) is still mocked, so `virtio_pci.c`
is not covered. Needs agent/L11-W03 (or main once it lands) merged for virtqueue.c and fake_vdev.c.
Differences from the FIFO mock (all pinned by tests that branch on `mock_is_ring`):
1. A bogus used id or an over-long claimed length is caught by the LAYER: `-EPROTO` once, queue poisoned,
   every later rx `-EIO`; the driver's `rx_bad_cookie`/`rx_bad_len` stay 0 (the mock lets the driver see it).
2. A duplicate completion is aliased onto the reposted descriptor (W06's documented limit): delivered, and
   17 of 16 rx buffers end up pending. Pinned as `ring-duplicate-*`.
3. (was: a poisoned ring leaked after a confirmed reset; fixed by W02 d27c07ec / W03 bddca0aa, ax_vq_destroy(vq, device_quiesced).) Now identical to the mock: teardown restores the DMA baseline.
4. `rx-repost-fail` is skipped: it needs `ax_vq_add` failure injection, which the real ring cannot do.

Known limits (L11 rulings, 2026-11-28): (a) layer-first rejection of bad ids/lengths is the intended layering;
(b) over the real ring a duplicate completion is indistinguishable from a legal completion of the reposted
buffer (the repost reuses the descriptor); it is memory-safe and pinned as `ring-duplicate-*`;
(c) a poisoned ring is freed after a CONFIRMED reset and leaked only after an unconfirmed one (checked by `layer-eproto-teardown-frees-dma` and `reset-timeout-buffers-not-freed`).
