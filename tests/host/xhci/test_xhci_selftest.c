/* SPDX-License-Identifier: MIT */
/* AXFLAGS: -DAX_BOOT_TEST -DAXV_TEST_PUTC=cap_putc */
/* MOCK: checks the line format of kernel/drivers/usb/xhci_selftest.c (what tests/boot/xhci-q35-run.sh parses)
 * against a stubbed public API. It does not say anything about a real controller: that needs the QEMU run. */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <sys/prctl.h>
#include <ax/types.h>
#include <ax/pci.h>
#include <ax/printk.h>
#include <ax/xhci.h>

__attribute__((constructor)) static void no_core(void) { prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); }

static char out[4096]; static size_t on;
void cap_putc(char c) { if (on < sizeof out - 1) out[on++] = c; out[on] = 0; }
void printk(const char *f, ...)
{
    char b[256]; va_list ap; size_t i;
    va_start(ap, f); vsnprintf(b, sizeof b, f, ap); va_end(ap);
    for (i = 0; b[i]; i++) cap_putc(b[i]);
}

static int init_rc, nports; static struct ax_usb_devinfo devs[4]; static int ndev_valid[4];
static struct ax_pci_dev PD; static int have_pd;
int ax_xhci_init(void) { return init_rc; }
int ax_xhci_port_count(void) { return nports; }
int ax_xhci_dev_info(int n, struct ax_usb_devinfo *o) { if (n < 0 || n >= nports || !ndev_valid[n]) return -1; *o = devs[n]; return 0; }
const struct ax_pci_dev *ax_pci_find_class(u32 c, u32 m, int n) { (void)c; (void)m; (void)n; return have_pd ? &PD : NULL; }

#include "../../../kernel/drivers/usb/xhci_selftest.c"

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); printf("--- output ---\n%s--------------\n", out); } } while (0)
#define HAS(s) (strstr(out, s) != NULL)

static int run(void) { on = 0; out[0] = 0; return ax_xhci_selftest(); }

int main(void)
{
    int r;
    puts("test_xhci_selftest: MOCK (stubbed public API, format check only)");
    memset(&PD, 0, sizeof PD); PD.vendor = 0x1b36; PD.device = 0x000d; PD.addr.bus = 0; PD.addr.dev = 3; PD.addr.fn = 0;

    /* controller present, one keyboard on port 2 */
    have_pd = 1; init_rc = AX_XHCI_OK; nports = 4; memset(ndev_valid, 0, sizeof ndev_valid);
    ndev_valid[1] = 1; devs[1] = (struct ax_usb_devinfo){ .port = 2, .slot_id = 1, .speed = 3, .vendor = 0x0627, .product = 0x0001, .valid = true };
    r = run();
    CHECK(r == 0);
    CHECK(HAS("AXV-TEST BEGIN xhci\n"));
    CHECK(HAS("\nxhci: controller 1b36:000d at 00:03.0\n"));
    CHECK(HAS("\nxhci: port 1 empty\n") && HAS("\nxhci: port 2 connected\n"));
    CHECK(HAS("\nxhci: device port 2 0627:0001 class 00 slot 1 speed 3\n"));
    CHECK(HAS("AXV-TEST END xhci pass=3 fail=0 skip=0\n"));
    CHECK(!HAS("xhci: none"));

    /* no controller at all: only "none", no controller/port/device line */
    have_pd = 0; init_rc = AX_XHCI_NONE; nports = 0;
    r = run();
    CHECK(r == 0 && HAS("\nxhci: none\n") && HAS("AXV-TEST END xhci pass=1 fail=0 skip=0\n"));
    CHECK(!HAS("xhci: controller") && !HAS("xhci: port") && !HAS("xhci: device"));

    /* driver says none although a class 0c0330 function exists: fail */
    have_pd = 1; init_rc = AX_XHCI_NONE;
    r = run(); CHECK(r == 1 && HAS("AXV-TEST FAIL xhci.init"));

    /* a device failed to enumerate (the cycle-bit mutant case): fail, not skip */
    init_rc = AX_XHCI_E_ENUM; nports = 4; memset(ndev_valid, 0, sizeof ndev_valid);
    r = run(); CHECK(r == 1 && HAS("AXV-TEST FAIL xhci.enumerate") && HAS("fail=1 skip=0"));

    /* hard init failure */
    init_rc = -1; r = run(); CHECK(r == 1 && HAS("AXV-TEST FAIL xhci.init") && HAS("AXV-TEST END xhci pass=0 fail=1 skip=0"));

    /* running controller with zero ports */
    init_rc = AX_XHCI_OK; nports = 0; r = run(); CHECK(r == 1 && HAS("AXV-TEST FAIL xhci.ports"));

    printf("test_xhci_selftest: %d checks, %d failures (MOCK)\n", checks, fails);
    return fails ? 1 : 0;
}
