/* SPDX-License-Identifier: GPL-3.0-only */
/* kernel/drivers/virtio/virtio_selftest.c - virtio-net QEMU selftest (T032, L11-W08).
 *
 * STATUS: UNRUN in QEMU. Compile-checked (freestanding, -Wall -Wextra) against ax/virtio.h v0.2 (L11-W01
 * 2c4033df) and ax/virtio_net.h (L11-W06 ed5309b6); virtio_pci.c / virtqueue.c are not in this tree yet,
 * so it has never been linked into a kernel or run. Whole file is compiled out unless
 * -DAX_VIRTIO_SELFTEST=1 or -DAX_VIRTIO_SELFTEST_HOOK=1, so it cannot break a normal build. Drives the driver through ax_vnet_*.
 *
 * What it does (suite "virtio-net", AXV-TEST marker format):
 *   probe the first virtio-net PCI device (1af4:1041), read the MAC from device config, set up
 *   the rx (0) and tx (1) queues, send an ARP request for the QEMU user-net gateway 10.0.2.2 and
 *   require an ARP reply from it within a bound. No device => FAIL "probe ENODEV" (never a pass).
 * Two ways in:
 *  (a) wrap: tests/qemu/virtio-net.sh builds with CFLAGS=-DAX_VIRTIO_SELFTEST=1 LDFLAGS=--wrap=kmain; this file
 *      defines __wrap_kmain, does the mm bring-up and ax_pci_init, and exits via isa-debug-exit 0x10 pass (QEMU 33)
 *      or 0x11 fail (35). Never combine with -DAX_DMA_SELFTEST (both define __wrap_kmain).
 *  (b) hook: -DAX_VIRTIO_SELFTEST_HOOK=1, no wrap. No __wrap_kmain here; L06's kmain (T043) calls virtio_selftest()
 *      (ax/virtio_selftest.h) after ax_pci_init(), gets the failure count and decides about exit. */
#if (defined(AX_VIRTIO_SELFTEST) && AX_VIRTIO_SELFTEST) || (defined(AX_VIRTIO_SELFTEST_HOOK) && AX_VIRTIO_SELFTEST_HOOK)

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <ax/printk.h>
#include <ax/serial.h>
#include <ax/debug_exit.h>
#include <ax/dma.h>
#include <ax/delay.h>
#include <ax/barrier.h>
#include <ax/pci.h>
#include <ax/pmm.h>
#include <ax/paging.h>
#include <ax/mm.h>
#include <ax/memmap.h>
#include <ax/early_alloc.h>
#include <ax/syscall.h>
#include <ax/virtio.h>
#include <ax/virtio_net.h>
#include <ax/virtio_selftest.h>

#define SUITE "virtio-net"
#define VIRTIO_VENDOR      0x1af4
#define VIRTIO_NET_MODERN  0x1041
#define ARP_LEN 42
#define REPLY_TIMEOUT_US 2000000u   /* bound for the ARP reply */

static int npass, nfail, nskip;
static void result(const char *name, bool ok, const char *why)
{
	if (ok) { printk("AXV-TEST PASS %s.%s\n", SUITE, name); npass++; }
	else    { printk("AXV-TEST FAIL %s.%s %s\n", SUITE, name, why ? why : "check failed"); nfail++; }
}
static void begin(void) { npass = nfail = nskip = 0; printk("AXV-TEST BEGIN " SUITE "\n"); }
static int end(void)
{
	printk("AXV-TEST END " SUITE " pass=%d fail=%d skip=%d\n", npass, nfail, nskip);
	return nfail;
}

/* ---- ARP frame build / parse (pure functions, also exercised with bad input below) ---- */
static const uint8_t GW_IP[4]    = { 10, 0, 2, 2 };
static const uint8_t GUEST_IP[4] = { 10, 0, 2, 15 };
static const uint8_t WANT_MAC[6] = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 };   /* what tests/qemu/virtio-net.sh passes as mac= */

static bool mem_eq(const uint8_t *a, const uint8_t *b, size_t n)
{
	for (size_t i = 0; i < n; i++) if (a[i] != b[i]) return false;
	return true;
}

static void build_arp_request(uint8_t *f, const uint8_t mac[6])
{
	for (size_t i = 0; i < 60; i++) f[i] = 0;       /* padded to the 60-byte Ethernet minimum */
	for (int i = 0; i < 6; i++) { f[i] = 0xff; f[6 + i] = mac[i]; }
	f[12] = 0x08; f[13] = 0x06;                      /* ARP */
	f[14] = 0; f[15] = 1;                            /* htype ethernet */
	f[16] = 0x08; f[17] = 0x00;                      /* ptype IPv4 */
	f[18] = 6; f[19] = 4;
	f[20] = 0; f[21] = 1;                            /* op request */
	for (int i = 0; i < 6; i++) f[22 + i] = mac[i];  /* sender hw */
	for (int i = 0; i < 4; i++) { f[28 + i] = GUEST_IP[i]; f[38 + i] = GW_IP[i]; }
}

/* True only for a complete ARP reply from the gateway addressed to us. len is the Ethernet frame length. */
static bool is_gateway_arp_reply(const uint8_t *f, size_t len, const uint8_t mac[6])
{
	if (len < ARP_LEN) return false;                                  /* too short: reject */
	if (f[12] != 0x08 || f[13] != 0x06) return false;                 /* not ARP */
	if (f[14] != 0 || f[15] != 1 || f[16] != 0x08 || f[17] != 0x00 || f[18] != 6 || f[19] != 4) return false;
	if (f[20] != 0 || f[21] != 2) return false;                       /* not a reply */
	if (!mem_eq(f + 28, GW_IP, 4)) return false;                      /* sender must be 10.0.2.2 */
	if (!mem_eq(f + 38, GUEST_IP, 4)) return false;                   /* target must be us */
	if (!mem_eq(f + 22, f + 6, 6)) return false;                      /* sender hw must equal Ethernet source */
	return mem_eq(f + 0, mac, 6) || mem_eq(f + 0, (const uint8_t[]){ 0xff, 0xff, 0xff, 0xff, 0xff, 0xff }, 6);
}

static const uint8_t GW_MAC[6] = { 0x52, 0x55, 0x0a, 0x00, 0x02, 0x02 };   /* QEMU user-net gateway MAC */

static void build_arp_reply(uint8_t *f, const uint8_t mac[6])
{
	for (size_t i = 0; i < 60; i++) f[i] = 0;
	for (int i = 0; i < 6; i++) { f[i] = mac[i]; f[6 + i] = GW_MAC[i]; f[22 + i] = GW_MAC[i]; f[32 + i] = mac[i]; }
	f[12] = 0x08; f[13] = 0x06; f[15] = 1; f[16] = 0x08; f[18] = 6; f[19] = 4; f[21] = 2;   /* op reply */
	for (int i = 0; i < 4; i++) { f[28 + i] = GW_IP[i]; f[38 + i] = GUEST_IP[i]; }
}

/* The reply checker is the only judge of the QEMU result, so prove it rejects bad input first. */
static void test_arp_parser(const uint8_t mac[6])
{
	uint8_t f[64];
	build_arp_request(f, mac);
	result("arp.request-is-not-reply", !is_gateway_arp_reply(f, 60, mac), "request accepted as reply");
	build_arp_reply(f, mac);
	result("arp.good-reply-accepted", is_gateway_arp_reply(f, 60, mac), "valid reply rejected");
	result("arp.reject-short", !is_gateway_arp_reply(f, ARP_LEN - 1, mac), "truncated frame accepted");
	result("arp.reject-empty", !is_gateway_arp_reply(f, 0, mac), "empty frame accepted");
	f[31] = 99;                                    /* sender IP 10.0.2.99 */
	result("arp.reject-wrong-sender", !is_gateway_arp_reply(f, 60, mac), "reply from wrong IP accepted");
	build_arp_reply(f, mac);
	f[13] = 0x00;                                  /* ethertype 0x0800 */
	result("arp.reject-not-arp", !is_gateway_arp_reply(f, 60, mac), "non-ARP frame accepted");
}

/* ---- device, through W06's driver ---- */
static struct ax_vnet vnet;     /* big: lives in .bss */

struct rxw { u8 *buf; u32 cap, len; int rc; };
static bool rx_ready(void *arg)
{
	struct rxw *w = arg;
	w->rc = ax_vnet_rx(&vnet, w->buf, w->cap, &w->len);
	return w->rc != -AX_EAGAIN;
}

/* Poll for frames until the gateway ARP reply shows up or the bound runs out. */
static bool wait_for_arp_reply(const uint8_t mac[6], uint32_t total_us, uint32_t *seen, uint32_t *errs)
{
	static uint8_t frame[AX_VNET_MAX_FRAME];
	uint64_t spent = 0;
	while (spent < total_us) {
		struct rxw w = { frame, sizeof frame, 0, 0 };
		const uint32_t slice = 100000;
		bool got = ax_poll_until_us(rx_ready, &w, slice);
		spent += slice;                       /* conservative when the clock is not running yet */
		if (!got) continue;
		if (w.rc != 0) { (*errs)++; continue; }
		(*seen)++;
		if (is_gateway_arp_reply(frame, w.len, mac)) return true;
	}
	return false;
}

/* The corruption knob (ax_vnet_selftest_inject) is compiled into virtio_net.c under AX_VIRTIO_SELFTEST or
 * AX_VIRTIO_SELFTEST_HOOK (W06 70c1cb7b). The #else below is only for a virtio_net.c without it: the inject cases report SKIP (honest, never a pass)
 * if virtio_net.c/.h ever stop honouring the hook flag. */
#if defined(AX_VIRTIO_SELFTEST) || defined(AX_VIRTIO_SELFTEST_HOOK)
/* Send one ARP request, set the knob, and require the first completion to be refused with `want_rc`
 * and the matching counter to rise. Uses ax_vnet_selftest_inject (needs -DAX_VIRTIO_SELFTEST or -DAX_VIRTIO_SELFTEST_HOOK). */
static void test_inject(const char *name, u32 kind, int want_rc, const uint8_t mac[6])
{
	static uint8_t frame[64], rxb[AX_VNET_MAX_FRAME];
	struct ax_vnet_stats a, b;
	build_arp_request(frame, mac);
	ax_vnet_stats_get(&vnet, &a);
	if (ax_vnet_tx(&vnet, frame, 60, 1000000) != 0) { result(name, false, "tx for the control failed"); return; }
	ax_vnet_selftest_inject = kind;
	struct rxw w = { rxb, sizeof rxb, 0, 0 };
	bool got = false;
	for (int i = 0; i < 20 && !got; i++) got = ax_poll_until_us(rx_ready, &w, 100000);   /* <= 2 s */
	ax_vnet_selftest_inject = AX_VNET_INJECT_NONE;
	ax_vnet_stats_get(&vnet, &b);
	bool counted = kind == AX_VNET_INJECT_BAD_ID ? b.rx_bad_cookie == a.rx_bad_cookie + 1
	                                             : b.rx_bad_len == a.rx_bad_len + 1;
	result(name, got && w.rc == want_rc && counted, "corrupted completion not refused/counted as expected");
}

#else
static void test_inject(const char *name, u32 kind, int want_rc, const uint8_t mac[6])
{
	(void)kind; (void)want_rc; (void)mac;
	printk("AXV-TEST SKIP %s.%s ax_vnet_selftest_inject not compiled in (virtio_net.c lacks the knob for this build)\n", SUITE, name);
	nskip++;
}
#endif

static void test_net(void)
{
	const struct ax_pci_dev *pci = ax_pci_find(VIRTIO_VENDOR, VIRTIO_NET_MODERN, 0);
	if (!pci) {
		printk("AXV-TEST FAIL " SUITE ".probe ENODEV: no virtio-net PCI device (1af4:1041)\n");
		nfail++;
		return;
	}
	result("probe.found", true, 0);
	int rc = ax_vnet_probe(pci, &vnet);
	if (rc != 0) printk("virtio-net: ax_vnet_probe returned %d\n", rc);
	result("probe.driver", rc == 0, "ax_vnet_probe failed");
	if (rc) return;

	const uint8_t *m = ax_vnet_mac(&vnet);
	result("mac.readable", m != NULL, "ax_vnet_mac returned NULL");
	if (!m) { ax_vnet_teardown(&vnet); return; }
	uint8_t mac[6];
	for (int i = 0; i < 6; i++) mac[i] = m[i];
	printk("virtio-net: mac %02x:%02x:%02x:%02x:%02x:%02x\n", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
	result("mac.matches-qemu-arg", mem_eq(mac, WANT_MAC, 6), "MAC differs from the mac= given to QEMU");

	/* Driver-side rejection controls: bad input must be refused, not sent. */
	uint8_t frame[64];
	build_arp_request(frame, mac);
	result("tx.reject-short", ax_vnet_tx(&vnet, frame, AX_VNET_MIN_FRAME - 1, 100000) == -AX_EINVAL,
	       "13-byte frame was not rejected with -EINVAL");
	result("tx.reject-too-big", ax_vnet_tx(&vnet, frame, AX_VNET_MAX_FRAME + 1, 100000) == -AX_EMSGSIZE,
	       "1515-byte frame was not rejected with -EMSGSIZE");
	result("tx.reject-null", ax_vnet_tx(&vnet, NULL, 60, 100000) == -AX_EINVAL, "NULL frame not rejected");
	struct ax_vnet_stats st0;
	ax_vnet_stats_get(&vnet, &st0);
	result("tx.rejected-counted", st0.tx_rejected >= 2 && st0.tx_frames == 0, "tx_rejected/tx_frames wrong after bad sends");

	/* The real exchange: ARP request for 10.0.2.2, expect its reply within the bound. */
	rc = ax_vnet_tx(&vnet, frame, 60, 1000000);
	if (rc) printk("virtio-net: ax_vnet_tx returned %d\n", rc);
	result("tx.sent", rc == 0, "ax_vnet_tx failed or timed out");
	uint32_t seen = 0, errs = 0;
	bool got = rc == 0 && wait_for_arp_reply(mac, REPLY_TIMEOUT_US, &seen, &errs);
	printk("virtio-net: frames received %u, rx errors %u\n", seen, errs);
	result("arp.reply-received", got, "no ARP reply from 10.0.2.2 within the bound");

	struct ax_vnet_stats st;
	ax_vnet_stats_get(&vnet, &st);
	result("stats.tx-one-frame", st.tx_frames == 1 && st.tx_timeouts == 0, "tx counters unexpected");
	result("stats.rx-clean", st.rx_bad_len == 0 && st.rx_bad_cookie == 0 && st.rx_too_big == 0 && st.rx_repost_fail == 0,
	       "rx error counters non-zero");
	/* Driver-side corruption controls (W06 knob, one shot): a completion whose length or cookie is
	 * corrupted must be refused, counted and never delivered. */
#if defined(AX_VIRTIO_SELFTEST) || defined(AX_VIRTIO_SELFTEST_HOOK)
	test_inject("inject.big-len", AX_VNET_INJECT_BIG_LEN, -AX_EPROTO, mac);
	test_inject("inject.short-len", AX_VNET_INJECT_SHORT_LEN, -AX_EPROTO, mac);
	test_inject("inject.bad-id", AX_VNET_INJECT_BAD_ID, -AX_EPROTO, mac);   /* W06 78bd3354: bad cookie is -EPROTO */
#else
	test_inject("inject.big-len", 0, 0, mac);
	test_inject("inject.short-len", 0, 0, mac);
	test_inject("inject.bad-id", 0, 0, mac);
#endif
	ax_vnet_teardown(&vnet);
	result("teardown", ax_vnet_mac(&vnet) == NULL, "device still up after teardown");
}

int virtio_selftest(void)
{
	begin();
	test_arp_parser(WANT_MAC);
	test_net();
	return end();
}

#ifndef AX_VIRTIO_SELFTEST_HOOK
/* ---- wrap path (tests/qemu/virtio-net.sh: -DAX_VIRTIO_SELFTEST=1, --wrap=kmain) ----
 * Replaces kmain, so it does the bring-up and the debug-exit itself. With -DAX_VIRTIO_SELFTEST_HOOK=1 none of
 * this exists: kmain (L06) brings mm and PCI up, calls virtio_selftest() and decides what to do with the result. */
#ifndef AX_VIRTIO_SELFTEST_NO_BRINGUP
/* Same bring-up order as kernel/mm/dma_selftest.c: this path replaces kmain, so it must do it itself. */
static bool mm_bringup(void)
{
	static struct ax_region regions[64];
	if (ax_mm_early_init() != 0) return false;
	size_t n = ax_memmap_boot(0, 0, regions, 64);
	if (n == (size_t)-1 || n == 0) return false;
	uint64_t pb, pl; ax_early_alloc_pool(&pb, &pl);
	struct ax_pmm_range res = { pb, pl };
	if (ax_pmm_init(regions, n, ax_boot_info()->hhdm_offset, &res, 1, 0) != AX_PMM_OK) return false;
	return ax_paging_init(ax_boot_info()->hhdm_offset) == 0;
}
#define BRINGUP_ENABLED 1
#endif

void __wrap_kmain(void)
{
	serial_init();
	printk("Axiovarn kernel booted (virtio selftest build)\n");
#ifdef BRINGUP_ENABLED
	if (!mm_bringup()) {
		printk("AXV-TEST BEGIN " SUITE "\n");
		printk("AXV-TEST FAIL " SUITE ".mm-bringup\n");
		printk("AXV-TEST END " SUITE " pass=0 fail=1 skip=0\n");
		ax_debug_exit(AX_EXIT_FAIL);
	}
#endif
	ax_pci_init();
	ax_debug_exit(virtio_selftest() ? AX_EXIT_FAIL : AX_EXIT_PASS);
}

#endif /* !AX_VIRTIO_SELFTEST_HOOK */

#endif /* AX_VIRTIO_SELFTEST || AX_VIRTIO_SELFTEST_HOOK */
