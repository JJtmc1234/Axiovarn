# virtio common layer (T032)

Public API: `kernel/include/ax/virtio.h` (v0.2, decisions in `agents/L11/T032-API-DECISIONS.md`).
Implementation (other L11 workers): `kernel/drivers/virtio/{virtio_pci.c,virtqueue.c}`. Status: API header
and this document only; nothing here has run in QEMU, and the example below is illustrative, not compiled.

## Scope and limits (v1)
- Modern virtio 1.x over PCI only. No legacy or transitional I/O path: a transitional-only device
  (no modern capabilities) probes to `-ENODEV`. `VIRTIO_F_VERSION_1` is mandatory and added by the layer.
- Split virtqueue only. No indirect descriptors, no packed ring, no event idx.
- Polling only. No interrupts (`ax_vq_set_callback` returns `-ENOTSUP`).
- Single CPU, not callable from IRQ context (same as the PMM and the DMA allocator, `docs/DMA.md`).
- At most 8 queues per device, queue size capped at 4096 entries, chains of 1..16 buffers.
- Errors are plain negative errno values.

## Lifecycle
1. `ax_virtio_probe(pci, ops, &dev)` (a failed probe leaves nothing to free): finds the common/notify/isr/device caps with `ax_pci_virtio_cap`, maps
   BARs, enables memory space and bus master, resets, sets ACKNOWLEDGE | DRIVER. `ops` NULL = real hardware.
   Capabilities that `ax_pci_virtio_cap` rejects (bar > 5, short notify cap) are skipped and the walk
   continues; the first valid cap of each cfg_type wins; only invalid caps for common or notify gives `-ENODEV`.
2. Optional `ax_virtio_set_feature_mask(&dev, allowed)` to drop bits the driver does not implement.
3. `ax_virtio_negotiate(&dev, want, required, &negotiated)` (`required` bits count as part of `want`). Missing `required` bits: `-ENOTSUP`. Device
   clears FEATURES_OK: `-ENODEV`, device left FAILED then reset.
4. `ax_virtio_queue_setup(&dev, index, max_size, &vq)` per queue. Size 0 from the device means unavailable
   (`-ENODEV`). Ring memory is one `AX_DMA_32BIT` allocation (`docs/DMA.md`), owned by the layer.
5. `ax_virtio_start(&dev)` sets DRIVER_OK.
6. I/O with `ax_vq_add`, `ax_vq_kick`, `ax_vq_get`.
7. Teardown: `ax_virtio_reset` then `ax_virtio_free`. On error use `ax_virtio_fail`.

## Requests
`ax_vq_add(vq, bufs, n, cookie)` queues a chain (direction may be mixed) and does not notify; call
`ax_vq_kick` once per batch. Several requests can be in flight. Buffer addresses are bus addresses
(`ax_phys_to_bus`, equal to physical here); the layer never touches caller buffers.
`ax_vq_get(vq, &cookie, &len)` returns 0 for one completion, `-EAGAIN` for none, `-EPROTO` for a bad used
id or a length above the chain's writable bytes (nothing consumed, queue poisoned). Per-request timeouts
belong to the caller (use `ax_virtio_now_us` / `ax_virtio_delay_us`); the layer only bounds reset and
status waits (1 s, `dev.reset_timeout_us`). `ax_virtio_now_us` and `ax_virtio_delay_us` are the ONLY clock
and sleep a driver may use, so host tests can substitute a fake clock; on a fake clock `ops->delay_us` must
advance `now_us`.
`ax_vq_size` is 1..4096 (a device may offer 1 or 2); drivers check it themselves. `ax_vq_add`: `-ENOSPC` when
n exceeds the free descriptors (including n > queue size), `-EINVAL` for NULL bufs, n == 0, n > 16, len 0,
phys 0 or NULL cookie. A chain with no writable buffer (net tx) is fine.

## Failure model
- `ax_virtio_reset` writes 0 and waits for read-back 0. On timeout it returns `-ETIMEDOUT`, **poisons**
  every queue (`ax_vq_add` returns `-EIO`, `ax_vq_poisoned` is true) and frees nothing, because the device
  may still DMA into the rings.
- After a poisoned queue `ax_vq_get` is safe and returns `-EPROTO` or `-EIO`, never a stale cookie.
- After a confirmed reset all queues are dead: in-flight cookies are dropped, and vq pointers must not be
  used again (invalid after `ax_virtio_free`); call `queue_setup` again.
- `ax_virtio_status(&dev)` reads device_status so a driver can see DEVICE_NEEDS_RESET (64).
- Ring memory is freed by the internal `ax_vq_destroy(vq, device_quiesced)` (kernel/drivers/virtio/virtqueue.h,
  not public) if and only if the device is quiesced: a confirmed reset, or the queue was never enabled.
  Poison does not matter for this. If the reset is unconfirmed, the rings are leaked on purpose (the device
  may still DMA into them) and `ax_virtio_free` returns `-EBUSY`.
- `ax_virtio_free` after a confirmed reset returns 0 and is idempotent. After an unconfirmed reset it leaks
  the rings on purpose and returns `-EBUSY`.

## Device config
`ax_virtio_cfg_read(dev, off, width, &out)` (width 1/2/4/8) is bounds-checked against `ax_virtio_cfg_len`
and retried while `config_generation` changes (up to 8 times, then `-EIO`). 64-bit fields are read as two
32-bit halves, low first. `ax_virtio_cfg_write` has the same checks without retry.

## Test injection
All register access, time, DMA and barriers go through `struct ax_virtio_ops`; host tests supply a fake
device, a fake clock and a fake DMA. Host attach (`ax_virtio_attach`) is internal to
`kernel/drivers/virtio/virtio_pci.h`, not part of the public header.

## Example (illustrative)
```c
struct ax_virtio_dev dev; struct ax_virtqueue *vq; u64 neg, cap;
if (ax_virtio_probe(pci, NULL, &dev) < 0) return -ENODEV;
if (ax_virtio_negotiate(&dev, 0, 0, &neg) < 0) return -ENODEV; /* negotiate already failed+reset the device */
if (ax_virtio_queue_setup(&dev, 0, 0, &vq) < 0) { ax_virtio_fail(&dev); ax_virtio_free(&dev); return -EIO; }
if (ax_virtio_start(&dev) < 0) { ax_virtio_fail(&dev); ax_virtio_free(&dev); return -EIO; }
ax_virtio_cfg_read(&dev, 0, 8, &cap);               /* blk capacity, generation safe */
struct ax_vq_buf b[2] = { { hdr_bus, 16, false }, { data_bus, 512, true } };
if (ax_vq_add(vq, b, 2, req) == 0) ax_vq_kick(vq);
void *done; u32 len;
while (ax_vq_get(vq, &done, &len) == -EAGAIN && ax_virtio_now_us(&dev) < deadline) { }
```
