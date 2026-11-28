<!-- SPDX-License-Identifier: MIT -->
# Host unit tests (T006, L04-W12)

Plain C on the dev host, no QEMU. Results are **host-tested, not QEMU-verified**.
Output uses the AXV-TEST format (docs/DECISIONS.md).

    make -C tests/host test                 # KSRC defaults to ../../kernel
    make -C tests/host test KSRC=/path/to/kernel-tree

Suites: host_gdt (descriptor encoders), host_idt (gate encoding), host_madt (MADT/RSDP/XSDT parser on
built fixtures), host_irq (vector table, shared/exclusive/noeoi/frame hooks, ISA layer with ioapic stubs).
A suite whose source is absent reports SKIP, never PASS. GDT/IDT expected values are hand-computed from
the Intel SDM, not produced by the code under test. Built with -Werror and ASan+UBSan.
`stubs/ax/log.h` stands in for L06/L07's ax/log.h until it lands (-idirafter, real header wins).
