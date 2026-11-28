/* SPDX-License-Identifier: GPL-3.0-only */
#include "fdt.h"

#define FDT_MAGIC       0xd00dfeedu
#define FDT_BEGIN_NODE  1u
#define FDT_END_NODE    2u
#define FDT_PROP        3u
#define FDT_NOP         4u
#define FDT_END         9u

#define HDR_SIZE   40u
#define MAXD       24
#define BAD_CELLS  0xffffffffu

struct fdt {
	const uint8_t *base;
	uint32_t total;
	uint32_t st_off, st_size;   /* structure block */
	uint32_t str_off, str_size; /* strings block */
};

struct item {
	uint32_t tok;
	const char *name; size_t nlen;   /* BEGIN_NODE: node name; PROP: property name */
	const uint8_t *val; uint32_t vlen; /* PROP only */
};

struct nodeinfo {
	uint32_t pos;            /* structure offset just after the node name */
	uint32_t pac, psc;       /* parent's #address-cells and #size-cells */
};

static uint32_t rd32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

/* Length of the NUL-terminated string at s, looking at no more than max bytes.
 * Returns max when no NUL is found (caller treats that as unterminated). */
static size_t bounded_len(const uint8_t *s, size_t max)
{
	size_t i = 0;
	while (i < max && s[i])
		i++;
	return i;
}

static int mem_eq(const void *a, const void *b, size_t n)
{
	const uint8_t *x = a, *y = b;
	for (size_t i = 0; i < n; i++)
		if (x[i] != y[i])
			return 0;
	return 1;
}

static int parse_header(const void *blob, size_t len, struct fdt *f)
{
	const uint8_t *b = blob;
	uint32_t total, version, last, o_st, s_st, o_str, s_str, o_rsv;

	if (!blob || len < HDR_SIZE)
		return AX_FDT_E_TRUNC;
	if (rd32(b) != FDT_MAGIC)
		return AX_FDT_E_MAGIC;
	total = rd32(b + 4);
	if (total < HDR_SIZE)
		return AX_FDT_E_HEADER;
	if (total > len)
		return AX_FDT_E_TRUNC;
	version = rd32(b + 20);
	last = rd32(b + 24);
	if (version < 17 || last > 17)
		return AX_FDT_E_VERSION;
	o_st = rd32(b + 8);
	o_str = rd32(b + 12);
	o_rsv = rd32(b + 16);
	s_str = rd32(b + 32);
	s_st = rd32(b + 36);
	if ((o_st & 3u) || (s_st & 3u) || (o_rsv & 7u))
		return AX_FDT_E_HEADER;
	if (o_st < HDR_SIZE || o_str < HDR_SIZE || o_rsv < HDR_SIZE || o_rsv > total)
		return AX_FDT_E_HEADER;
	if ((uint64_t)o_st + s_st > total || (uint64_t)o_str + s_str > total)
		return AX_FDT_E_HEADER;
	f->base = b;
	f->total = total;
	f->st_off = o_st; f->st_size = s_st;
	f->str_off = o_str; f->str_size = s_str;
	return AX_FDT_OK;
}

/* Read the next BEGIN_NODE, END_NODE, PROP or END item, skipping NOPs. */
static int next_item(const struct fdt *f, uint32_t *pos, struct item *it)
{
	const uint8_t *st = f->base + f->st_off;
	uint32_t p = *pos;

	for (;;) {
		uint32_t tok;
		if (p > f->st_size || f->st_size - p < 4)
			return AX_FDT_E_STRUCT;
		tok = rd32(st + p);
		p += 4;
		if (tok == FDT_NOP)
			continue;
		it->tok = tok;
		if (tok == FDT_BEGIN_NODE) {
			size_t room = f->st_size - p;
			size_t n = bounded_len(st + p, room);
			if (n >= room)
				return AX_FDT_E_STRUCT;   /* no NUL inside the block */
			it->name = (const char *)(st + p);
			it->nlen = n;
			p += (uint32_t)((n + 1 + 3) & ~(size_t)3);
		} else if (tok == FDT_PROP) {
			uint32_t vlen, noff;
			const uint8_t *strs = f->base + f->str_off;
			size_t n;
			if (f->st_size - p < 8)
				return AX_FDT_E_STRUCT;
			vlen = rd32(st + p);
			noff = rd32(st + p + 4);
			p += 8;
			if (vlen > f->st_size - p)
				return AX_FDT_E_STRUCT;
			it->val = st + p;
			it->vlen = vlen;
			p += (uint32_t)(((uint64_t)vlen + 3) & ~(uint64_t)3);
			if (p > f->st_size)
				return AX_FDT_E_STRUCT;
			if (noff >= f->str_size)
				return AX_FDT_E_STRUCT;
			n = bounded_len(strs + noff, f->str_size - noff);
			if (n >= f->str_size - noff)
				return AX_FDT_E_STRUCT;
			it->name = (const char *)(strs + noff);
			it->nlen = n;
		} else if (tok != FDT_END_NODE && tok != FDT_END) {
			return AX_FDT_E_STRUCT;
		}
		*pos = p;
		return AX_FDT_OK;
	}
}

/* Does path component comp[0..cl) name the node `name`? A component without
 * '@' also matches "name@unit". */
static int comp_match(const char *comp, size_t cl, const char *name, size_t nl)
{
	if (cl == nl && mem_eq(comp, name, cl))
		return 1;
	for (size_t i = 0; i < cl; i++)
		if (comp[i] == '@')
			return 0;
	return nl > cl && name[cl] == '@' && mem_eq(comp, name, cl);
}

static int lookup_node(const struct fdt *f, const char *path, size_t plen,
		       struct nodeinfo *out)
{
	const char *cs[MAXD];
	size_t cl[MAXD];
	uint32_t ac[MAXD], sc[MAXD];
	int ncomp = 0, depth = -1, chain = -1, seen_root = 0;
	uint32_t pos = 0;
	struct item it;
	size_t i = 0;
	int r;

	if (plen == 0 || path[0] != '/')
		return AX_FDT_E_PATH;
	while (i < plen) {
		size_t s;
		while (i < plen && path[i] == '/')
			i++;
		if (i >= plen)
			break;
		s = i;
		while (i < plen && path[i] != '/')
			i++;
		if (ncomp >= MAXD)
			return AX_FDT_E_PATH;
		cs[ncomp] = path + s;
		cl[ncomp] = i - s;
		ncomp++;
	}

	for (;;) {
		r = next_item(f, &pos, &it);
		if (r)
			return r;
		switch (it.tok) {
		case FDT_BEGIN_NODE:
			if (depth + 1 >= MAXD)
				return AX_FDT_E_STRUCT;
			depth++;
			ac[depth] = 2;
			sc[depth] = 1;
			if (depth == 0) {
				if (seen_root)
					return AX_FDT_E_STRUCT;
				seen_root = 1;
				chain = 0;
			} else if (chain == depth - 1 && depth <= ncomp &&
				   comp_match(cs[depth - 1], cl[depth - 1], it.name, it.nlen)) {
				chain = depth;
			}
			if (chain == depth && depth == ncomp) {
				out->pos = pos;
				out->pac = depth ? ac[depth - 1] : 2;
				out->psc = depth ? sc[depth - 1] : 1;
				return AX_FDT_OK;
			}
			break;
		case FDT_END_NODE:
			if (depth < 0)
				return AX_FDT_E_STRUCT;
			if (chain == depth)
				chain = depth - 1;
			depth--;
			break;
		case FDT_PROP:
			if (depth < 0)
				return AX_FDT_E_STRUCT;
			if (it.nlen == 14 && mem_eq(it.name, "#address-cells", 14))
				ac[depth] = it.vlen == 4 ? rd32(it.val) : BAD_CELLS;
			else if (it.nlen == 11 && mem_eq(it.name, "#size-cells", 11))
				sc[depth] = it.vlen == 4 ? rd32(it.val) : BAD_CELLS;
			break;
		default: /* FDT_END */
			return depth == -1 ? AX_FDT_E_NOTFOUND : AX_FDT_E_STRUCT;
		}
	}
}

/* Find property `name` among the properties that directly follow a node name. */
static int get_prop(const struct fdt *f, uint32_t pos, const char *name, size_t nl,
		    const uint8_t **val, uint32_t *vlen)
{
	struct item it;
	int r;

	for (;;) {
		r = next_item(f, &pos, &it);
		if (r)
			return r;
		if (it.tok != FDT_PROP)
			return AX_FDT_E_NOTFOUND;
		if (it.nlen == nl && mem_eq(it.name, name, nl)) {
			*val = it.val;
			*vlen = it.vlen;
			return AX_FDT_OK;
		}
	}
}

static int is_cells_ok(uint32_t c)
{
	return c == 1 || c == 2;
}

static uint64_t rd_cells(const uint8_t *p, uint32_t cells)
{
	uint64_t v = 0;
	for (uint32_t i = 0; i < cells; i++)
		v = (v << 32) | rd32(p + 4 * i);
	return v;
}

int ax_fdt_totalsize(const void *blob, size_t avail, size_t *out)
{
	const uint8_t *b = blob;
	if (!blob || !out || avail < 8)
		return AX_FDT_E_TRUNC;
	if (rd32(b) != FDT_MAGIC)
		return AX_FDT_E_MAGIC;
	*out = rd32(b + 4);
	return AX_FDT_OK;
}

int ax_fdt_check(const void *blob, size_t len)
{
	struct fdt f;
	return parse_header(blob, len, &f);
}

int ax_fdt_stdout_reg(const void *blob, size_t len, uint64_t *base, uint64_t *size)
{
	struct fdt f;
	struct nodeinfo ni;
	const uint8_t *v;
	uint32_t vl;
	const char *path;
	size_t plen;
	int r;

	if (!base || !size)
		return AX_FDT_E_PATH;
	r = parse_header(blob, len, &f);
	if (r)
		return r;

	/* /chosen/stdout-path (legacy name accepted as a fallback) */
	r = lookup_node(&f, "/chosen", 7, &ni);
	if (r)
		return r;
	r = get_prop(&f, ni.pos, "stdout-path", 11, &v, &vl);
	if (r == AX_FDT_E_NOTFOUND)
		r = get_prop(&f, ni.pos, "linux,stdout-path", 17, &v, &vl);
	if (r)
		return r;
	if (vl == 0 || bounded_len(v, vl) >= vl)
		return AX_FDT_E_PATH;            /* empty or not NUL terminated */
	path = (const char *)v;
	plen = bounded_len(v, vl);
	for (size_t i = 0; i < plen; i++)       /* strip ":options" */
		if (path[i] == ':') {
			plen = i;
			break;
		}
	if (plen == 0)
		return AX_FDT_E_PATH;

	if (path[0] != '/') {                   /* alias name */
		const uint8_t *av;
		uint32_t al;
		r = lookup_node(&f, "/aliases", 8, &ni);
		if (r)
			return r;
		r = get_prop(&f, ni.pos, path, plen, &av, &al);
		if (r)
			return r;
		if (al == 0 || bounded_len(av, al) >= al)
			return AX_FDT_E_PATH;
		path = (const char *)av;
		plen = bounded_len(av, al);
		if (plen == 0 || path[0] != '/')
			return AX_FDT_E_PATH;
	}

	r = lookup_node(&f, path, plen, &ni);
	if (r)
		return r;
	if (!is_cells_ok(ni.pac) || !is_cells_ok(ni.psc))
		return AX_FDT_E_CELLS;
	r = get_prop(&f, ni.pos, "reg", 3, &v, &vl);
	if (r)
		return r;
	if (vl < 4u * (ni.pac + ni.psc))
		return AX_FDT_E_REG;
	*base = rd_cells(v, ni.pac);
	*size = rd_cells(v + 4 * ni.pac, ni.psc);
	return AX_FDT_OK;
}

const char *ax_fdt_strerror(int err)
{
	switch (err) {
	case AX_FDT_OK: return "ok";
	case AX_FDT_E_TRUNC: return "truncated";
	case AX_FDT_E_MAGIC: return "bad magic";
	case AX_FDT_E_VERSION: return "unsupported version";
	case AX_FDT_E_HEADER: return "bad header offsets";
	case AX_FDT_E_STRUCT: return "malformed structure block";
	case AX_FDT_E_NOTFOUND: return "not found";
	case AX_FDT_E_CELLS: return "unsupported cell size";
	case AX_FDT_E_REG: return "reg too short";
	case AX_FDT_E_PATH: return "bad stdout-path or alias";
	default: return "unknown error";
	}
}
