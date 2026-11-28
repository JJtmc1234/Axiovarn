/* SPDX-License-Identifier: GPL-3.0-only */
/* ACPI RSDP/RSDT/XSDT/MADT parser. See acpi_madt.h. Owner: L04-W06. */
#include "acpi_madt.h"

#define SDT_HDR_LEN   36u
#define MADT_ENTRIES  44u   /* header + lapic addr + flags */
#define MAX_SDT_LEN   (16u * 1024u * 1024u)

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t rd64(const uint8_t *p) { return rd32(p) | ((uint64_t)rd32(p + 4) << 32); }

static int sig_eq(const uint8_t *p, const char *s, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (p[i] != (uint8_t)s[i])
			return 0;
	return 1;
}

static int sum_ok(const uint8_t *p, size_t n)
{
	uint8_t s = 0;
	for (size_t i = 0; i < n; i++)
		s = (uint8_t)(s + p[i]);
	return s == 0;
}

int acpi_madt_parse(const void *madt, size_t avail, struct acpi_madt_info *out)
{
	const uint8_t *t = madt;

	if (!t || !out)
		return ACPI_E_INVAL;
	{
		uint8_t *o = (uint8_t *)out;
		for (size_t i = 0; i < sizeof(*out); i++)
			o[i] = 0;
	}
	if (avail < MADT_ENTRIES)
		return ACPI_E_TRUNC;
	if (!sig_eq(t, "APIC", 4))
		return ACPI_E_BADSIG;
	uint32_t len = rd32(t + 4);
	if (len < MADT_ENTRIES || len > avail)
		return ACPI_E_TRUNC;
	if (!sum_ok(t, len))
		return ACPI_E_BADSUM;

	out->lapic_base = rd32(t + 36);
	out->madt_flags = rd32(t + 40);

	size_t off = MADT_ENTRIES;
	while (off + 2 <= len) {
		uint8_t type = t[off], elen = t[off + 1];
		const uint8_t *e = t + off;

		if (elen < 2 || off + elen > len)
			return ACPI_E_TRUNC;

		switch (type) {
		case 0: /* processor local APIC */
			if (elen < 8) return ACPI_E_TRUNC;
			if (out->ncpus < ACPI_MAX_CPUS) {
				struct acpi_cpu *c = &out->cpus[out->ncpus++];
				c->acpi_uid = e[2];
				c->apic_id = e[3];
				c->flags = rd32(e + 4);
				c->is_x2apic = 0;
			} else out->truncated = 1;
			break;
		case 9: /* processor local x2APIC */
			if (elen < 16) return ACPI_E_TRUNC;
			if (out->ncpus < ACPI_MAX_CPUS) {
				struct acpi_cpu *c = &out->cpus[out->ncpus++];
				c->apic_id = rd32(e + 4);
				c->flags = rd32(e + 8);
				c->acpi_uid = rd32(e + 12);
				c->is_x2apic = 1;
			} else out->truncated = 1;
			break;
		case 1: /* I/O APIC */
			if (elen < 12) return ACPI_E_TRUNC;
			if (out->nioapics < ACPI_MAX_IOAPICS) {
				struct acpi_ioapic *io = &out->ioapics[out->nioapics++];
				io->id = e[2];
				io->addr = rd32(e + 4);
				io->gsi_base = rd32(e + 8);
			} else out->truncated = 1;
			break;
		case 2: /* interrupt source override */
			if (elen < 10) return ACPI_E_TRUNC;
			if (out->noverrides < ACPI_MAX_OVERRIDES) {
				struct acpi_iso *o = &out->overrides[out->noverrides++];
				o->bus = e[2];
				o->source = e[3];
				o->gsi = rd32(e + 4);
				o->flags = rd16(e + 8);
			} else out->truncated = 1;
			break;
		case 4: /* local APIC NMI: uid u8 (0xFF = all), flags u16, lint u8 */
			if (elen < 6) return ACPI_E_TRUNC;
			if (out->nnmis < ACPI_MAX_NMIS) {
				struct acpi_nmi *n = &out->nmis[out->nnmis++];
				n->acpi_uid = e[2] == 0xFF ? 0xFFFFFFFFu : e[2];
				n->flags = rd16(e + 3);
				n->lint = e[5];
			} else out->truncated = 1;
			break;
		case 10: /* local x2APIC NMI: flags u16, uid u32, lint u8 */
			if (elen < 12) return ACPI_E_TRUNC;
			if (out->nnmis < ACPI_MAX_NMIS) {
				struct acpi_nmi *n = &out->nmis[out->nnmis++];
				n->flags = rd16(e + 2);
				n->acpi_uid = rd32(e + 4);
				n->lint = e[8];
			} else out->truncated = 1;
			break;
		case 5: /* local APIC address override */
			if (elen < 12) return ACPI_E_TRUNC;
			out->lapic_base = rd64(e + 4);
			break;
		default: /* NMI source (3), GIC, etc.: not used on x86 boot, skipped */
			break;
		}
		off += elen;
	}
	return ACPI_OK;
}

/* Map and validate an SDT, returning its pointer and length. */
static int map_sdt(acpi_map_fn map, void *ctx, uint64_t phys, const uint8_t **out, uint32_t *len)
{
	const uint8_t *h = map(phys, SDT_HDR_LEN, ctx);
	if (!h)
		return ACPI_E_MAP;
	uint32_t l = rd32(h + 4);
	if (l < SDT_HDR_LEN || l > MAX_SDT_LEN)
		return ACPI_E_TRUNC;
	const uint8_t *t = map(phys, l, ctx);
	if (!t)
		return ACPI_E_MAP;
	if (!sum_ok(t, l))
		return ACPI_E_BADSUM;
	*out = t;
	*len = l;
	return ACPI_OK;
}

int acpi_find_madt(const void *rsdp, acpi_map_fn map, void *ctx, uint64_t *madt_phys)
{
	const uint8_t *r = rsdp;

	if (!r || !map || !madt_phys)
		return ACPI_E_INVAL;
	if (!sig_eq(r, "RSD PTR ", 8))
		return ACPI_E_BADSIG;
	if (!sum_ok(r, 20))
		return ACPI_E_BADSUM;

	uint8_t rev = r[15];
	uint64_t root = rd32(r + 16);
	size_t esz = 4;

	if (rev >= 2) {
		uint32_t rlen = rd32(r + 20);
		if (rlen < 36 || rlen > 4096)
			return ACPI_E_TRUNC;
		if (!sum_ok(r, rlen))
			return ACPI_E_BADSUM;
		uint64_t x = rd64(r + 24);
		if (x) {
			root = x;
			esz = 8;
		}
	}
	if (!root)
		return ACPI_E_NOTFOUND;

	const uint8_t *s;
	uint32_t slen;
	int rc = map_sdt(map, ctx, root, &s, &slen);
	if (rc)
		return rc;
	if (!sig_eq(s, esz == 8 ? "XSDT" : "RSDT", 4))
		return ACPI_E_BADSIG;

	for (size_t off = SDT_HDR_LEN; off + esz <= slen; off += esz) {
		uint64_t p = esz == 8 ? rd64(s + off) : rd32(s + off);
		if (!p)
			continue;
		const uint8_t *h = map(p, SDT_HDR_LEN, ctx);
		if (!h)
			return ACPI_E_MAP;
		if (sig_eq(h, "APIC", 4)) {
			*madt_phys = p;
			return ACPI_OK;
		}
	}
	return ACPI_E_NOTFOUND;
}

int acpi_madt_load(const void *rsdp, acpi_map_fn map, void *ctx, struct acpi_madt_info *out)
{
	uint64_t phys;
	const uint8_t *t;
	uint32_t len;
	int rc = acpi_find_madt(rsdp, map, ctx, &phys);
	if (rc)
		return rc;
	rc = map_sdt(map, ctx, phys, &t, &len);
	if (rc)
		return rc;
	return acpi_madt_parse(t, len, out);
}

void acpi_isa_irq_to_gsi(const struct acpi_madt_info *info, uint8_t irq,
			 uint32_t *gsi, uint16_t *flags)
{
	*gsi = irq;
	*flags = 0;
	for (uint32_t i = 0; i < info->noverrides; i++) {
		if (info->overrides[i].bus == 0 && info->overrides[i].source == irq) {
			*gsi = info->overrides[i].gsi;
			*flags = info->overrides[i].flags;
			return;
		}
	}
}
