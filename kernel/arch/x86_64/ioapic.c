/* SPDX-License-Identifier: GPL-3.0-only */
/* Axiovarn I/O APIC driver (T006, L04-W07). */
#include <ax/ioapic.h>
#include <ax/irq.h>  /* ax_lapic_id */
#include <ax/mmio.h> /* ax_mmio_map */

#define IOREGSEL 0x00
#define IOWIN    0x10
#define REG_VER  0x01
#define REG_REDIR(n) (0x10 + 2 * (n))

#define RED_POL_LOW (1u << 13)
#define RED_LEVEL   (1u << 15)
#define RED_MASK    (1u << 16)

struct ioapic {
	uint8_t id;
	uint8_t nentries;
	uint32_t gsi_base;
	uint64_t phys;
	volatile uint8_t *base;
};

struct override {
	uint8_t present;
	uint32_t gsi;
	uint16_t flags;
};

static struct ioapic ioapics[AX_IOAPIC_MAX];
static int nioapics;
static struct override overrides[16];
static uint8_t dest_id;
static int inited;

#ifdef AX_IOAPIC_HOST
/* host unit test supplies a simulated register file, keyed by the base ax_mmio_map returned */
uint32_t ax_ioapic_hw_read(volatile uint8_t *base, uint8_t reg);
void ax_ioapic_hw_write(volatile uint8_t *base, uint8_t reg, uint32_t val);
#define hw_read(io, reg) ax_ioapic_hw_read((io)->base, (reg))
#define hw_write(io, reg, val) ax_ioapic_hw_write((io)->base, (reg), (val))
#else
static uint32_t hw_read(struct ioapic *io, uint8_t reg)
{
	*(volatile uint32_t *)(io->base + IOREGSEL) = reg;
	return *(volatile uint32_t *)(io->base + IOWIN);
}

static void hw_write(struct ioapic *io, uint8_t reg, uint32_t val)
{
	*(volatile uint32_t *)(io->base + IOREGSEL) = reg;
	*(volatile uint32_t *)(io->base + IOWIN) = val;
}
#endif

int ax_ioapic_add(uint8_t id, uint64_t phys_base, uint32_t gsi_base)
{
	if (inited || nioapics >= AX_IOAPIC_MAX || !phys_base)
		return AX_IOAPIC_EINVAL;
	for (int i = 0; i < nioapics; i++)
		if (ioapics[i].gsi_base == gsi_base || ioapics[i].phys == phys_base)
			return AX_IOAPIC_EINVAL;
	ioapics[nioapics].id = id;
	ioapics[nioapics].phys = phys_base;
	ioapics[nioapics].gsi_base = gsi_base;
	nioapics++;
	return 0;
}

int ax_ioapic_add_override(uint8_t isa_irq, uint32_t gsi, uint16_t madt_flags)
{
	if (isa_irq >= 16)
		return AX_IOAPIC_EINVAL;
	overrides[isa_irq].present = 1;
	overrides[isa_irq].gsi = gsi;
	overrides[isa_irq].flags = madt_flags;
	return 0;
}

uint32_t ax_ioapic_isa_to_gsi(uint8_t isa_irq)
{
	if (isa_irq < 16 && overrides[isa_irq].present)
		return overrides[isa_irq].gsi;
	return isa_irq;
}

int ax_ioapic_has_override(uint32_t gsi)
{
	for (unsigned i = 0; i < 16; i++)
		if (overrides[i].present && overrides[i].gsi == gsi)
			return 1;
	return 0;
}

static struct ioapic *find(uint32_t gsi, uint32_t *pin)
{
	for (int i = 0; i < nioapics; i++) {
		struct ioapic *io = &ioapics[i];
		if (gsi >= io->gsi_base && gsi - io->gsi_base < io->nentries) {
			*pin = gsi - io->gsi_base;
			return io;
		}
	}
	return 0;
}

int ax_ioapic_init(uint64_t hhdm_unused)
{
	(void)hhdm_unused;
	if (inited)
		return 0;
	if (nioapics == 0)
		return AX_IOAPIC_ENOENT;
	dest_id = (uint8_t)ax_lapic_id();
	for (int i = 0; i < nioapics; i++) {
		struct ioapic *io = &ioapics[i];
		io->base = (volatile uint8_t *)ax_mmio_map(io->phys, 0x1000);
		if (!io->base)
			return AX_IOAPIC_EINVAL; /* never touch hhdm+phys */
		io->nentries = (uint8_t)(((hw_read(io, REG_VER) >> 16) & 0xff) + 1);
		for (uint32_t p = 0; p < io->nentries; p++)
			hw_write(io, REG_REDIR(p), RED_MASK);
	}
	inited = 1;
	return 0;
}

int ax_ioapic_route(uint32_t gsi, uint8_t vector, uint32_t flags)
{
	uint32_t pin, lo;
	struct ioapic *io;
	int level = !!(flags & AX_IOAPIC_LEVEL);
	int low = !!(flags & AX_IOAPIC_ACTIVE_LOW);

	if (!inited || vector < 32)
		return AX_IOAPIC_EINVAL;
	io = find(gsi, &pin);
	if (!io)
		return AX_IOAPIC_ENOENT;

	if (flags & AX_IOAPIC_FROM_MADT) {
		/* ISA bus defaults: edge, active high */
		int found = 0;
		for (int i = 0; i < 16; i++) {
			if (!overrides[i].present || overrides[i].gsi != gsi)
				continue;
			uint16_t f = overrides[i].flags;
			found = 1;
			level = (f & AX_MPS_TRIG_MASK) == AX_MPS_TRIG_LEVEL;
			low = (f & AX_MPS_POL_MASK) == AX_MPS_POL_LOW;
			break;
		}
		if (!found && gsi < 16) {
			level = 0;
			low = 0;
		}
	}

	lo = vector | (level ? RED_LEVEL : 0) | (low ? RED_POL_LOW : 0);
	/* keep masked while the destination is written */
	hw_write(io, REG_REDIR(pin), lo | RED_MASK);
	hw_write(io, REG_REDIR(pin) + 1, (uint32_t)dest_id << 24);
	if (!(flags & AX_IOAPIC_MASKED))
		hw_write(io, REG_REDIR(pin), lo);
	return 0;
}

static int set_mask(uint32_t gsi, int mask)
{
	uint32_t pin, lo;
	struct ioapic *io;

	if (!inited)
		return AX_IOAPIC_EINVAL;
	io = find(gsi, &pin);
	if (!io)
		return AX_IOAPIC_ENOENT;
	lo = hw_read(io, REG_REDIR(pin));
	lo = mask ? (lo | RED_MASK) : (lo & ~RED_MASK);
	hw_write(io, REG_REDIR(pin), lo);
	return 0;
}

int ax_ioapic_mask(uint32_t gsi)   { return set_mask(gsi, 1); }
int ax_ioapic_unmask(uint32_t gsi) { return set_mask(gsi, 0); }
