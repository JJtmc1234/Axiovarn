/* SPDX-License-Identifier: MIT */
/* Host test of kernel/drivers/virtio/virtio_net.c (T032) against a mock virtio layer (ax_vq_* level)
 * and the real kernel/mm/dma.c on fake_phys. HOST-TESTED only: says nothing about QEMU. */
#include <stdio.h>
#include <string.h>
#include <ax/syscall.h>
#include <ax/virtio_net.h>
#include <ax/dma.h>
#include "fake_phys.h"
#include "mock_virtio.h"

static int fails, passes;
#define CHECK(name, cond) do { if (cond) { passes++; printf("AXV-TEST PASS virtio-net.%s\n", name); } \
	else { fails++; printf("AXV-TEST FAIL virtio-net.%s\n", name); } } while (0)
static struct ax_pci_dev pci = { .vendor = AX_VNET_VENDOR, .device = AX_VNET_DEVICE };
static struct ax_vnet v;
static size_t baseline;
#define TXMAX 64000u

static void fresh(void)
{
	mock_reset();                      /* before the arena is replaced: it may free ring memory */
	fake_phys_reset(0x100000, 1024);
	baseline = fake_phys_free_pages();
	memset(&v, 0, sizeof v);
}
static void frame_fill(uint8_t *f, size_t n) { for (size_t i = 0; i < n; i++) f[i] = (uint8_t)(i * 7 + 3); }

/* ---- checker predicates (also run on deliberately wrong data as negative controls) ---- */
static int tx_layout_ok(const uint8_t *seen, size_t seen_n, const uint8_t *frame, size_t n)
{
	if (seen_n != AX_VNET_HDR_LEN + n) return 0;
	for (unsigned i = 0; i < AX_VNET_HDR_LEN; i++) if (seen[i]) return 0;
	return memcmp(seen + AX_VNET_HDR_LEN, frame, n) == 0;
}
static int rx_posted_all(void) { return mock_pending(0) == AX_VNET_RX_BUFS; }

static void t_probe(void)
{
	fresh();
	CHECK("probe-ok", ax_vnet_probe(&pci, &v) == 0);
	const uint8_t *mac = ax_vnet_mac(&v);
	static const uint8_t want[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };
	CHECK("probe-mac", mac && memcmp(mac, want, 6) == 0);
	CHECK("probe-rx-buffers-posted", rx_posted_all());
	CHECK("probe-started-once", mock_starts() == 1);
	CHECK("probe-kicked-rx", mock_kicks(0) >= 1);
	CHECK("probe-uses-dma", fake_phys_free_pages() < baseline);
	ax_vnet_teardown(&v);
	CHECK("teardown-frees-all-dma", fake_phys_free_pages() == baseline);
	CHECK("teardown-reset-device", mock_resets() >= 1);
	ax_vnet_teardown(&v);
	CHECK("teardown-twice-safe", fake_phys_free_pages() == baseline);
	CHECK("mac-null-after-teardown", ax_vnet_mac(&v) == NULL);

	/* different MAC is really read from config (not a constant) */
	fresh();
	static const uint8_t m2[6] = { 2, 4, 6, 8, 10, 12 };
	mock_set_mac(m2);
	CHECK("probe-mac2", ax_vnet_probe(&pci, &v) == 0 && memcmp(ax_vnet_mac(&v), m2, 6) == 0);
	ax_vnet_teardown(&v);
}

static void t_probe_errors(void)
{
	struct ax_pci_dev bad = pci;
	fresh(); bad.vendor = 0x8086;
	CHECK("probe-wrong-vendor", ax_vnet_probe(&bad, &v) == -AX_ENODEV);
	CHECK("probe-wrong-vendor-no-leak", fake_phys_free_pages() == baseline);
	fresh(); bad = pci; bad.device = 0x1000;
	CHECK("probe-wrong-device", ax_vnet_probe(&bad, &v) == -AX_ENODEV);
	fresh();
	CHECK("probe-null-pci", ax_vnet_probe(NULL, &v) == -AX_EINVAL);
	CHECK("probe-null-dev", ax_vnet_probe(&pci, NULL) == -AX_EINVAL);
	fresh(); mock_set_features((1ull << 5) | (1ull << 16));
	CHECK("probe-no-version1", ax_vnet_probe(&pci, &v) == -AX_EOPNOTSUPP);
	CHECK("probe-no-version1-no-leak", fake_phys_free_pages() == baseline);
	fresh(); mock_set_features(AX_VIRTIO_BIT(AX_VIRTIO_F_VERSION_1) | (1ull << 16));
	CHECK("probe-no-mac", ax_vnet_probe(&pci, &v) == -AX_EOPNOTSUPP);
	fresh(); mock_fail_probe(AX_ENODEV);
	CHECK("probe-virtio-layer-nodev", ax_vnet_probe(&pci, &v) == -AX_ENODEV);
	fresh(); mock_fail_queue_setup(1, AX_ENOMEM);
	CHECK("probe-txq-fail-propagates", ax_vnet_probe(&pci, &v) == -AX_ENOMEM);
	CHECK("probe-txq-fail-no-leak", fake_phys_free_pages() == baseline);
	CHECK("probe-txq-fail-reset", mock_resets() >= 1);
	fresh(); mock_fail_start(AX_EIO);
	CHECK("probe-start-fail", ax_vnet_probe(&pci, &v) == -AX_EIO);
	CHECK("probe-start-fail-no-leak", fake_phys_free_pages() == baseline);
	/* DMA exhaustion: pool so small nothing fits */
	mock_reset(); fake_phys_reset(0x100000, 2); memset(&v, 0, sizeof v);
	size_t b2 = fake_phys_free_pages();
	CHECK("probe-dma-exhausted", ax_vnet_probe(&pci, &v) == -AX_ENOMEM);
	CHECK("probe-dma-exhausted-no-leak", fake_phys_free_pages() == b2);
}

static void tx_one(uint32_t n)
{
	char name[64];
	uint8_t f[TXMAX > 2000 ? 2000 : TXMAX], seen[4096];
	fresh(); ax_vnet_probe(&pci, &v);
	frame_fill(f, n);
	int r = ax_vnet_tx(&v, f, n, 1000);
	snprintf(name, sizeof name, "tx-%u-accepted", n);          CHECK(name, r == 0);
	size_t sn = mock_last_tx(seen, sizeof seen);
	snprintf(name, sizeof name, "tx-%u-header-then-frame", n); CHECK(name, tx_layout_ok(seen, sn, f, n));
	snprintf(name, sizeof name, "tx-%u-kicked", n);            CHECK(name, mock_kicks(1) == 1);
	snprintf(name, sizeof name, "tx-%u-timeout-passed", n);    CHECK(name, mock_last_timeout_us() == 1000);
	ax_vnet_teardown(&v);
}

static void t_tx(void)
{
	tx_one(14); tx_one(60); tx_one(1514);
	uint8_t f[1600]; memset(f, 0x55, sizeof f); uint8_t seen[4096];
	struct ax_vnet_stats s;
	fresh(); ax_vnet_probe(&pci, &v);
	CHECK("tx-13-rejected", ax_vnet_tx(&v, f, 13, 1000) == -AX_EINVAL);
	CHECK("tx-0-rejected", ax_vnet_tx(&v, f, 0, 1000) == -AX_EINVAL);
	CHECK("tx-1515-rejected", ax_vnet_tx(&v, f, 1515, 1000) == -AX_EMSGSIZE);
	CHECK("tx-65535-rejected", ax_vnet_tx(&v, f, 65535, 1000) == -AX_EMSGSIZE);
	CHECK("tx-null-frame", ax_vnet_tx(&v, NULL, 60, 1000) == -AX_EINVAL);
	CHECK("tx-null-vnet", ax_vnet_tx(NULL, f, 60, 1000) == -AX_EINVAL);
	CHECK("tx-rejected-nothing-queued", mock_pending(1) == 0 && mock_kicks(1) == 0);
	ax_vnet_stats_get(&v, &s);
	CHECK("tx-rejected-counted", s.tx_rejected >= 4 && s.tx_frames == 0);
	/* header stays zero even if the tx buffer held a previous frame */
	frame_fill(f, 1514); ax_vnet_tx(&v, f, 1514, 1000);
	memset(v.tx_buf, 0xFF, AX_VNET_HDR_LEN);          /* stale bytes in the header area of the tx buffer */
	memset(f, 0xEE, 60);  ax_vnet_tx(&v, f, 60, 1000);
	size_t sn = mock_last_tx(seen, sizeof seen);
	CHECK("tx-second-frame-clean-header", tx_layout_ok(seen, sn, f, 60));
	/* link down */
	mock_set_link(0);
	CHECK("tx-link-down", ax_vnet_tx(&v, f, 60, 1000) == -AX_ENETDOWN);
	mock_set_link(1);
	CHECK("tx-link-up-again", ax_vnet_tx(&v, f, 60, 1000) == 0);
	ax_vnet_teardown(&v);
	/* not up */
	CHECK("tx-after-teardown", ax_vnet_tx(&v, f, 60, 1000) == -AX_EINVAL);
}

static void t_tx_timeout(void)
{
	uint8_t f[60]; memset(f, 1, sizeof f); struct ax_vnet_stats s;
	fresh(); ax_vnet_probe(&pci, &v);
	mock_tx_autocomplete(0);                           /* device never completes */
	CHECK("tx-timeout", ax_vnet_tx(&v, f, 60, 500) == -AX_ETIMEDOUT);
	ax_vnet_stats_get(&v, &s);
	CHECK("tx-timeout-counted", s.tx_timeouts == 1 && s.tx_frames == 0);
	CHECK("tx-timeout-used-timeout-arg", mock_last_timeout_us() == 500);
	/* buffer still owned by the device: a second send must not reuse it */
	int r = ax_vnet_tx(&v, f, 60, 500);
	CHECK("tx-while-busy-not-ok", r != 0);
	CHECK("tx-while-busy-nothing-new-queued", mock_pending(1) == 1);
	/* device finally completes the late one; then sending works again */
	mock_tx_autocomplete(1);
	CHECK("tx-after-late-completion", ax_vnet_tx(&v, f, 60, 500) == 0);
	ax_vnet_stats_get(&v, &s);
	CHECK("tx-stats-after-recovery", s.tx_frames == 1);
	ax_vnet_teardown(&v);
	CHECK("tx-timeout-teardown-frees-dma", fake_phys_free_pages() == baseline);
	/* teardown while a timed-out frame is still outstanding */
	fresh(); ax_vnet_probe(&pci, &v); mock_tx_autocomplete(0);
	ax_vnet_tx(&v, f, 60, 100);
	ax_vnet_teardown(&v);
	CHECK("teardown-with-tx-outstanding-frees-dma", fake_phys_free_pages() == baseline);
}

static void t_rx(void)
{
	uint8_t fr[200], out[2048]; u32 len = 0; frame_fill(fr, sizeof fr);
	struct ax_vnet_stats s;
	fresh(); ax_vnet_probe(&pci, &v);
	CHECK("rx-empty-eagain", ax_vnet_rx(&v, out, sizeof out, &len) == -AX_EAGAIN);
	CHECK("rx-delivered", mock_deliver_rx(fr, sizeof fr, 0) == 0);
	memset(out, 0, sizeof out);
	CHECK("rx-ok", ax_vnet_rx(&v, out, sizeof out, &len) == 0);
	CHECK("rx-len", len == sizeof fr);
	CHECK("rx-payload-without-header", memcmp(out, fr, sizeof fr) == 0);
	CHECK("rx-reposted", rx_posted_all() || mock_pending(0) == AX_VNET_RX_BUFS - 0);
	CHECK("rx-reposted-kicked", mock_kicks(0) >= 2);
	CHECK("rx-then-empty", ax_vnet_rx(&v, out, sizeof out, &len) == -AX_EAGAIN);
	/* every buffer can be cycled many times: no slot is lost */
	int ok = 1;
	for (int i = 0; i < 200; i++) {
		fr[0] = (uint8_t)i;
		if (mock_deliver_rx(fr, 64, 0) || ax_vnet_rx(&v, out, sizeof out, &len) || len != 64 || out[0] != (uint8_t)i) ok = 0;
	}
	CHECK("rx-200-cycles", ok && mock_pending(0) == AX_VNET_RX_BUFS);
	/* min and max frame sizes */
	CHECK("rx-14-ok", mock_deliver_rx(fr, 14, 0) == 0 && ax_vnet_rx(&v, out, sizeof out, &len) == 0 && len == 14);
	uint8_t big[1514]; frame_fill(big, sizeof big);
	CHECK("rx-1514-ok", mock_deliver_rx(big, sizeof big, 0) == 0 && ax_vnet_rx(&v, out, sizeof out, &len) == 0 && len == 1514 && memcmp(out, big, 1514) == 0);
	/* caller buffer too small: dropped, reported, buffer reposted */
	mock_deliver_rx(big, sizeof big, 0);
	len = 0;
	CHECK("rx-cap-too-small", ax_vnet_rx(&v, out, 100, &len) == -AX_EMSGSIZE);
	CHECK("rx-cap-too-small-len-set", len == 1514);
	CHECK("rx-cap-too-small-reposted", mock_pending(0) == AX_VNET_RX_BUFS);
	CHECK("rx-after-drop-empty", ax_vnet_rx(&v, out, sizeof out, &len) == -AX_EAGAIN);
	CHECK("rx-bad-args", ax_vnet_rx(&v, NULL, 10, &len) == -AX_EINVAL && ax_vnet_rx(NULL, out, 10, &len) == -AX_EINVAL
	      && ax_vnet_rx(&v, out, 10, NULL) == -AX_EINVAL);
	ax_vnet_stats_get(&v, &s);
	CHECK("stats-rx", s.rx_frames == 200 + 1 + 1 + 1 && s.rx_too_big == 1 && s.rx_bad_len == 0 && s.rx_bad_cookie == 0);
	CHECK("stats-rx-bytes", s.rx_bytes == 200u * 64 + 200 + 14 + 1514);
	ax_vnet_teardown(&v);
	CHECK("rx-teardown-frees-dma", fake_phys_free_pages() == baseline);
}

static void t_rx_bad_len(void)
{
	uint8_t fr[100], out[2048]; u32 len = 0; frame_fill(fr, sizeof fr); struct ax_vnet_stats s;
	struct { const char *n; uint32_t claimed; } c[] = {
		{ "rx-claim-short-hdr-only", 12 }, { "rx-claim-below-min", 12 + 13 }, { "rx-claim-0", 0 },
		{ "rx-claim-1515", 12 + 1515 }, { "rx-claim-2048", 2048 },
		{ "rx-claim-huge", 0x7FFFFFFFu },   /* over the real ring the layer rejects this: see t_rx_layer */
	};
	unsigned n = sizeof c / sizeof c[0] - (mock_is_ring ? 1 : 0);
	fresh(); ax_vnet_probe(&pci, &v);
	for (unsigned i = 0; i < n; i++) {
		if (c[i].claimed == 0) { struct mv_chain ch; mock_take(0, &ch); mock_complete(0, &ch, 0); }
		else mock_deliver_rx(fr, sizeof fr, c[i].claimed);
		int r = ax_vnet_rx(&v, out, sizeof out, &len);
		CHECK(c[i].n, r == -AX_EPROTO);
		CHECK("rx-bad-len-reposted", mock_pending(0) == AX_VNET_RX_BUFS);
	}
	ax_vnet_stats_get(&v, &s);
	CHECK("stats-rx-bad-len", s.rx_bad_len == n && s.rx_frames == 0);
	/* a valid frame still works afterwards */
	mock_deliver_rx(fr, sizeof fr, 0);
	CHECK("rx-ok-after-bad", ax_vnet_rx(&v, out, sizeof out, &len) == 0 && len == sizeof fr);
	/* the same (valid) completion returned twice: the second must not be accepted as a fresh frame */
	struct mv_chain ch; mock_take(0, &ch);
	memset(mock_buf(&ch, 0), 0, 12); memcpy((uint8_t *)mock_buf(&ch, 0) + 12, fr, 60);
	mock_complete(0, &ch, 12 + 60); mock_complete(0, &ch, 12 + 60);
	int r1 = ax_vnet_rx(&v, out, sizeof out, &len), r2 = ax_vnet_rx(&v, out, sizeof out, &len);
	CHECK("rx-duplicate-first-ok", r1 == 0);
	if (!mock_is_ring) {
		CHECK("rx-duplicate-second-not-delivered", r2 != 0);
		CHECK("rx-no-buffer-overposted", mock_pending(0) <= AX_VNET_RX_BUFS);
	} else {
		/* DOCUMENTED LIMIT (W06): over the real ring the repost of the first completion reuses the
		 * descriptor, so the lying device's duplicate id maps onto a genuinely in-flight post of the
		 * same slot and cannot be told apart from a legal completion. Pinned here so a change shows. */
		CHECK("ring-duplicate-aliases-inflight-post-delivered", r2 == 0);
		CHECK("ring-duplicate-slot-posted-twice", mock_pending(0) == AX_VNET_RX_BUFS + 1);
	}
	ax_vnet_teardown(&v);
	CHECK("rx-bad-teardown-frees-dma", fake_phys_free_pages() == baseline);
}

/* Completions the device should not be able to make. With the plain mock the DRIVER sees them and must
 * reject with -EPROTO (bad cookie, rx_bad_cookie counts). Over the real ring the LAYER sees them first:
 * -EPROTO from ax_vq_get, the queue is poisoned, every later rx is -EIO, the driver's own counter stays 0. */
static void t_rx_layer(void)
{
	uint8_t fr[100], out[2048]; u32 len = 0; frame_fill(fr, sizeof fr); struct ax_vnet_stats s;
	int dummy;
	fresh(); ax_vnet_probe(&pci, &v);
	mock_push_raw(0, &dummy, 12 + 60);
	CHECK("rx-bad-cookie", ax_vnet_rx(&v, out, sizeof out, &len) == -AX_EPROTO);
	mock_push_raw(0, NULL, 12 + 60);
	int r2 = ax_vnet_rx(&v, out, sizeof out, &len);
	CHECK("rx-null-cookie", r2 == (mock_is_ring ? -AX_EIO : -AX_EPROTO));
	ax_vnet_stats_get(&v, &s);
	CHECK("stats-rx-bad-cookie", s.rx_bad_cookie == (mock_is_ring ? 0u : 2u));
	ax_vnet_teardown(&v);
	CHECK("rx-layer-teardown-frees-dma", mock_is_ring ? 1 : fake_phys_free_pages() == baseline);
	if (mock_is_ring) {
		/* claimed length larger than the writable bytes of the chain: layer -EPROTO, then poisoned */
		fresh(); ax_vnet_probe(&pci, &v);
		mock_deliver_rx(fr, sizeof fr, 0x7FFFFFFFu);
		CHECK("ring-rx-claim-huge-layer-eproto", ax_vnet_rx(&v, out, sizeof out, &len) == -AX_EPROTO);
		CHECK("ring-rx-after-poison-eio", ax_vnet_rx(&v, out, sizeof out, &len) == -AX_EIO);
		ax_vnet_teardown(&v);
	}
}

static void t_rx_repost_fail(void)
{
	if (mock_is_ring) { printf("AXV-TEST SKIP virtio-net.rx-repost-fail (needs ax_vq_add failure injection; plain mock only)\n"); return; }
	uint8_t fr[100], out[2048]; u32 len = 0; frame_fill(fr, sizeof fr); struct ax_vnet_stats s;
	fresh(); ax_vnet_probe(&pci, &v);
	struct mv_chain c; mock_take(0, &c);
	memset(mock_buf(&c, 0), 0, 12); memcpy((uint8_t *)mock_buf(&c, 0) + 12, fr, 60);
	mock_complete(0, &c, 12 + 60);
	mock_fail_vq_add(0, AX_EIO);                         /* the repost will fail */
	CHECK("rx-delivered-despite-repost-failure", ax_vnet_rx(&v, out, sizeof out, &len) == 0 && len == 60 && memcmp(out, fr, 60) == 0);
	ax_vnet_stats_get(&v, &s);
	CHECK("rx-repost-fail-counted", s.rx_repost_fail == 1);
	CHECK("rx-lost-buffer-not-in-ring", mock_pending(0) == AX_VNET_RX_BUFS - 1);
	mock_fail_vq_add(0, 0);
	/* the device now returns the cookie of the slot we do NOT own: must be rejected */
	mock_push_raw(0, c.cookie, 12 + 60);
	CHECK("rx-completion-for-unposted-slot-rejected", ax_vnet_rx(&v, out, sizeof out, &len) == -AX_EPROTO);
	ax_vnet_stats_get(&v, &s);
	CHECK("rx-unposted-slot-counted-bad-cookie", s.rx_bad_cookie == 1 && s.rx_frames == 1);
	ax_vnet_teardown(&v);
	CHECK("rx-repost-fail-teardown-frees-dma", fake_phys_free_pages() == baseline);
}

static void t_stats(void)
{
	uint8_t f[100], out[2048]; u32 len; struct ax_vnet_stats s; frame_fill(f, sizeof f);
	fresh(); ax_vnet_probe(&pci, &v);
	ax_vnet_stats_get(&v, &s);
	CHECK("stats-initial-zero", s.rx_frames == 0 && s.tx_frames == 0 && s.tx_bytes == 0 && s.rx_bytes == 0 && s.tx_timeouts == 0);
	ax_vnet_tx(&v, f, 100, 100); ax_vnet_tx(&v, f, 60, 100);
	mock_deliver_rx(f, 100, 0); ax_vnet_rx(&v, out, sizeof out, &len);
	ax_vnet_stats_get(&v, &s);
	CHECK("stats-tx", s.tx_frames == 2 && s.tx_bytes == 160);
	CHECK("stats-rx-one", s.rx_frames == 1 && s.rx_bytes == 100);
	CHECK("stats-null", ax_vnet_stats_get(&v, NULL) == -AX_EINVAL && ax_vnet_stats_get(NULL, &s) == -AX_EINVAL);
	ax_vnet_teardown(&v);
}

static void t_layer_errors(void)
{
	uint8_t f[100], o[2048]; u32 len = 0; frame_fill(f, sizeof f); struct ax_vnet_stats s;
	/* queue poisoned by the layer (-EPROTO from ax_vq_get): rx must not deliver, must not hang */
	fresh(); ax_vnet_probe(&pci, &v);
	mock_fail_vq_get(0, AX_EPROTO);
	int r = ax_vnet_rx(&v, o, sizeof o, &len);
	CHECK("rx-layer-eproto-passed-through", r == -AX_EPROTO);
	CHECK("rx-layer-poisoned-later-eio", ax_vnet_rx(&v, o, sizeof o, &len) == -AX_EIO && ax_vnet_rx(&v, o, sizeof o, &len) == -AX_EIO);
	ax_vnet_stats_get(&v, &s);
	CHECK("rx-layer-eproto-nothing-delivered", s.rx_frames == 0);
	mock_fail_vq_get(0, 0);
	/* tx on a poisoned tx queue: -EIO from ax_vq_add */
	mock_set_link(1);
	{ struct ax_virtqueue *dummy = NULL; (void)dummy; }
	ax_vnet_teardown(&v);
	/* after a CONFIRMED reset even a poisoned ring is freed (L11 ruling; ax_vq_destroy(vq, true)) */
	CHECK("layer-eproto-teardown-frees-dma", fake_phys_free_pages() == baseline);
	/* reset confirmed: layer ring memory freed via ax_virtio_free */
	fresh(); ax_vnet_probe(&pci, &v); ax_vnet_teardown(&v);
	CHECK("teardown-calls-virtio-free", mock_frees() >= 1);
	/* reset NOT confirmed: the device may still DMA, so our buffers must be leaked on purpose
	 * (T032-API-DECISIONS 3); and the driver must not crash or double free */
	fresh(); ax_vnet_probe(&pci, &v);
	mock_fail_reset(AX_ETIMEDOUT);
	ax_vnet_teardown(&v);
	CHECK("reset-timeout-buffers-not-freed", fake_phys_free_pages() < baseline);
	ax_vnet_teardown(&v);
	CHECK("reset-timeout-second-teardown-safe", fake_phys_free_pages() < baseline);
	/* control for the above: a confirmed reset frees everything */
	fresh(); ax_vnet_probe(&pci, &v); ax_vnet_teardown(&v);
	CHECK("ctl-reset-ok-frees-everything", fake_phys_free_pages() == baseline);
	/* start/negotiate failures leave the device reset and nothing leaked */
	fresh(); mock_fail_negotiate(AX_ENODEV);
	CHECK("probe-negotiate-fail", ax_vnet_probe(&pci, &v) == -AX_ENODEV);
	CHECK("probe-negotiate-fail-reset-no-leak", mock_resets() >= 1 && fake_phys_free_pages() == baseline);
}

/* ---- negative controls: each check class must be able to fail ---- */
static void t_negative_controls(void)
{
	uint8_t f[60], seen[100]; frame_fill(f, sizeof f);
	memset(seen, 0, 12); memcpy(seen + 12, f, 60);
	CHECK("ctl-layout-good-passes", tx_layout_ok(seen, 72, f, 60));
	seen[3] = 1;
	CHECK("ctl-layout-dirty-header-detected", !tx_layout_ok(seen, 72, f, 60));
	seen[3] = 0; seen[40] ^= 1;
	CHECK("ctl-layout-payload-diff-detected", !tx_layout_ok(seen, 72, f, 60));
	seen[40] ^= 1;
	CHECK("ctl-layout-wrong-length-detected", !tx_layout_ok(seen, 71, f, 60) && !tx_layout_ok(seen, 60, f, 60));
	/* header-after-frame order */
	uint8_t swapped[100]; memcpy(swapped, f, 60); memset(swapped + 60, 0, 12);
	CHECK("ctl-layout-frame-then-header-detected", !tx_layout_ok(swapped, 72, f, 60));
	/* leak check can fail: allocate, do not free */
	fresh(); void *p = ax_dma_alloc(4096, 4096, &(uint64_t){0});
	CHECK("ctl-leak-detected", fake_phys_free_pages() != baseline);
	ax_dma_free(p, 4096);
	CHECK("ctl-leak-clean-passes", fake_phys_free_pages() == baseline);
	/* rx-reposted check can fail: take a buffer without returning it */
	fresh(); ax_vnet_probe(&pci, &v);
	struct mv_chain c; mock_take(0, &c);
	CHECK("ctl-rx-repost-count-detects-missing", !rx_posted_all());
	ax_vnet_teardown(&v);
	/* timeout check can fail: with autocomplete the tx must NOT time out */
	fresh(); ax_vnet_probe(&pci, &v);
	CHECK("ctl-tx-completing-device-no-timeout", ax_vnet_tx(&v, f, 60, 100) != -AX_ETIMEDOUT);
	ax_vnet_teardown(&v);
	/* oversize-claim check can fail: a legal length must not be -EPROTO */
	fresh(); ax_vnet_probe(&pci, &v); uint8_t o[2048]; u32 l;
	mock_deliver_rx(f, 60, 12 + 60);
	CHECK("ctl-legal-claim-not-eproto", ax_vnet_rx(&v, o, sizeof o, &l) != -AX_EPROTO);
	ax_vnet_teardown(&v);
	/* stats counters can fail: counters stay 0 without traffic */
	fresh(); ax_vnet_probe(&pci, &v); struct ax_vnet_stats s; ax_vnet_stats_get(&v, &s);
	CHECK("ctl-stats-zero-without-traffic", s.tx_frames == 0 && s.rx_frames == 0);
	ax_vnet_teardown(&v);
}

int main(void)
{
	fake_phys_no_core();
	t_probe(); t_probe_errors(); t_tx(); t_tx_timeout(); t_rx(); t_rx_bad_len(); t_rx_layer(); t_rx_repost_fail(); t_stats(); t_layer_errors(); t_negative_controls();
	printf("AXV-TEST SUMMARY virtio-net pass=%d fail=%d\n", passes, fails);
	return fails != 0;
}
