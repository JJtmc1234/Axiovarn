/* SPDX-License-Identifier: MIT */
/* MOCK: 0xCF8/0xCFC port-I/O layer over the fake bus legacy view. Not hardware. Owner: L01-W08.
 * Provides the mock_inX and mock_outX functions that W02 pci_legacy.c uses when built with
 * -DAX_PCI_LEGACY_MOCK_PORTS. Attach a bus with fb_ports_attach(fb) first (segment 0 only).
 * Data port 0xCFC+n at width w reaches config offset (cf8 & 0xFC)+n at true width w. */
#ifndef AX_TESTS_FAKEBUS_PORTS_H
#define AX_TESTS_FAKEBUS_PORTS_H
#include "fakebus.h"

void fb_ports_attach(struct fakebus *fb);
uint32_t fb_ports_cf8(void);                 /* current address latch */
unsigned fb_ports_count(void);               /* number of port accesses since attach */
unsigned fb_ports_bad(void);                 /* accesses to CF8 that were not 32-bit, or data accesses crossing a dword */

u8  mock_inb(u16 port);
u16 mock_inw(u16 port);
u32 mock_inl(u16 port);
void mock_outb(u16 port, u8 v);
void mock_outw(u16 port, u16 v);
void mock_outl(u16 port, u32 v);
#endif
