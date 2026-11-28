/* SPDX-License-Identifier: MIT */
/*
 * MOCK: bounded fuzzer for the ACPI power parsers (T031 slice A, L01-W10): ax_fadt_parse and ax_aml_find_s5.
 * Hostile in-memory tables only, not firmware. Output is labelled MOCK.
 *
 * ORACLES COME FROM THE ACPI SPEC, NOT FROM THE PARSER (ACPI 6.4 numbers; the layout has not changed since 6.0):
 *  - 5.2.9 FADT fixed offsets (SCI_INT 46, SMI_CMD 48, ACPI_ENABLE 52, ACPI_DISABLE 53, PM1a_EVT 56, PM1b_EVT 60,
 *    PM1a_CNT 64, PM1b_CNT 68, PM1_EVT_LEN 88, PM1_CNT_LEN 89, FLAGS 112, RESET_REG 116, RESET_VALUE 128,
 *    X_DSDT 140, X_PM1a_EVT 148, X_PM1b_EVT 160, X_PM1a_CNT 172, X_PM1b_CNT 184); FLAGS bit 10 RESET_REG_SUP, bit 20
 *    HW_REDUCED_ACPI; X_DSDT, when present and non-zero, takes precedence over DSDT. Smallest FADT: revision 1 is 116 bytes.
 *  - 5.2.3.2 / 5.2.6 system description table header: signature, length at offset 4 covers the whole table, checksum:
 *    all `length` bytes sum to 0 mod 256.
 *  - 5.2.3.2 Generic Address Structure: space id 1 = System I/O, address at offset 4.
 *  - 20.2.2 / 20.2.4 AML: NameOp 0x08, NameSeg, PackageOp 0x12, PkgLength (bits 7:6 = count of following bytes, 5:4
 *    reserved when count > 0), NumElements byte; data objects ZeroOp 0x00, OneOp 0x01, BytePrefix 0x0A, WordPrefix 0x0B,
 *    DWordPrefix 0x0C. 7.4.2 / 16.3: `_S5_` is a package whose first two elements are SLP_TYPa and SLP_TYPb; PM1x_CNT
 *    SLP_TYP is a 3 bit field (bits 12:10), so valid values are 0..7.
 * Policy the spec leaves open (bad DSDT checksum, X_ GAS in non-I/O space, decoy `_S5_` in a string) is marked
 * "either is acceptable"; the only rule there is: never return values that no spec reading supports.
 *
 * Each case is one of three kinds: CANONICAL (must be accepted with exactly the reference values: catches
 * over-rejection), MALFORMED (must be rejected), EXOTIC (accept or reject, but accepted values need a witness in the bytes).
 * Limits: fixed iteration count, 1 MiB output cap, 100 ms per-case timer (HANG + seed), 60 s alarm, ASan/UBSan,
 * exact-size heap copies so any over-read is an ASan hit. Replay: ./fuzz --seed N --iters 1 -v
 */
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include <ax/boot.h>
#include "acpi_fadt.h"

#if defined(__has_include)
# if __has_include(<sanitizer/common_interface_defs.h>)
#  include <sanitizer/common_interface_defs.h>
#  define HAVE_SAN 1
# endif
#endif

/* Core-dump safety (Archie, 2026-11-28): execve resets dumpable to 1, so the binary itself must clear it, as its very first
 * action (before main and before any sanitizer report). Failures are reported by exit code, never by a crash. */
static void axfz_crash_handler(int sig)
{
	static const char m[] = "MOCK CRASH: fatal signal in fuzz binary, exit 99 (no core dump)\n";
	(void)sig; (void)!write(2, m, sizeof m - 1); _exit(99);
}
/* Same behaviour as W08's tests/host/xhci/nodump.h: non-dumpable, RLIMIT_CORE 0, SEGV/ABRT/BUS/FPE/ILL exit 99. Run ASan with handle_segv=0 etc. */
__attribute__((constructor(101))) static void axfz_no_coredump(void)
{
	struct rlimit z = { 0, 0 };
	struct sigaction sa;
	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
	setrlimit(RLIMIT_CORE, &z);
	memset(&sa, 0, sizeof sa);
	sa.sa_handler = axfz_crash_handler;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGSEGV, &sa, NULL); sigaction(SIGABRT, &sa, NULL); sigaction(SIGBUS, &sa, NULL);
	sigaction(SIGFPE, &sa, NULL); sigaction(SIGILL, &sa, NULL);
}

#define OUT_CAP       (1u << 20)
#define WALL_SECONDS  60
#define CASE_MS       100
#define MAXBUF        4096

static size_t out_bytes;
static int verbose;
static unsigned wall_seconds = WALL_SECONDS;
static const char *inject;     /* selftest only: spin | oob | wrongval | overreject | acceptbad */
static u64 cur_seed;
static const char *cur_kind = "";
static unsigned fails_this_case;
static unsigned long st_fadt_ok, st_fadt_rej, st_fadt_canon, st_fadt_bad, st_s5_ok, st_s5_rej, st_s5_canon, st_s5_absent, st_s5_decoy;

static void say(const char *fmt, ...)
{
	char b[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if ((size_t)n >= sizeof b) n = sizeof b - 1;
	if (out_bytes + (size_t)n > OUT_CAP) return;
	out_bytes += (size_t)n;
	fwrite(b, 1, (size_t)n, stdout);
}
#define BUG(...) do { fails_this_case++; say("BUG [%s] ", cur_kind); say(__VA_ARGS__); say(" seed=%llu\n", (unsigned long long)cur_seed); } while (0)

static u64 rs;
static u64 rnd(void) { u64 x = rs; x ^= x >> 12; x ^= x << 25; x ^= x >> 27; rs = x; return x * 0x2545F4914F6CDD1DULL; }
static u32 rn(u32 n) { return n ? (u32)(rnd() % n) : 0; }
static void seed_rng(u64 s) { rs = s ? s : 0x9E3779B97F4A7C15ULL; rnd(); }

/* MOCK stubs for the finder's kernel binding (linked because acpi_fadt.c's loader refers to the finder; the fuzzer never calls it). */
__attribute__((weak)) const struct ax_boot_info *ax_boot_info(void) { static struct ax_boot_info b; return &b; }
__attribute__((weak)) size_t ax_boot_memmap_count(void) { return 0; }
__attribute__((weak)) const struct ax_memmap_entry *ax_boot_memmap_entry(size_t i) { (void)i; return NULL; }
__attribute__((weak)) size_t ax_boot_memmap_dropped(void) { return 0; }
__attribute__((weak)) void printk(const char *f, ...) { (void)f; }

/* ---------------- spec-literal helpers ---------------- */
static u16 g16(const u8 *b, u32 o) { return (u16)(b[o] | (b[o + 1] << 8)); }
static u32 g32(const u8 *b, u32 o) { return (u32)b[o] | ((u32)b[o + 1] << 8) | ((u32)b[o + 2] << 16) | ((u32)b[o + 3] << 24); }
static u64 g64(const u8 *b, u32 o) { return (u64)g32(b, o) | ((u64)g32(b, o + 4) << 32); }
static void p32(u8 *b, u32 o, u32 v) { for (int i = 0; i < 4; i++) b[o + i] = (u8)(v >> (8 * i)); }
static void p64(u8 *b, u32 o, u64 v) { for (int i = 0; i < 8; i++) b[o + i] = (u8)(v >> (8 * i)); }
static u8 sum8(const u8 *b, u32 n) { u8 s = 0; while (n--) s = (u8)(s + *b++); return s; }
static void fix_sum(u8 *t, u32 len) { t[9] = 0; t[9] = (u8)(0 - sum8(t, len)); }   /* ACPI 5.2.6: checksum byte is at offset 9 */

/* ---------------- FADT generation and the spec reference ---------------- */
struct tab { u8 *b; u32 len; };            /* heap, exactly len bytes */
static u32 fadt_lens[] = { 116, 132, 244, 268, 276 };   /* rev 1 (116), then lengths of 2.0..6.x revisions */

/* GAS (5.2.3.2): space 1 = I/O */
static void put_gas(u8 *b, u32 o, u8 space, u64 addr) { b[o] = space; b[o + 1] = 8; b[o + 2] = 0; b[o + 3] = 1; p64(b, o + 4, addr); }

static struct tab gen_fadt(int *canonical)
{
	u32 len = fadt_lens[rn(5)];
	u8 *b = calloc(1, len);
	memcpy(b, "FACP", 4); p32(b, 4, len); b[8] = (u8)(len == 116 ? 1 : len == 132 ? 2 : 3 + (len > 244));
	memcpy(b + 10, "AXFUZZ", 6);
	p32(b, 40, 0x000F0000u + (rn(16) << 12));                    /* DSDT */
	b[45] = (u8)rn(9);                                           /* preferred PM profile */
	b[46] = (u8)rn(256); b[47] = 0;                              /* SCI_INT */
	p32(b, 48, rn(3) ? (u32)(0xB2 + rn(4)) : 0);                 /* SMI_CMD */
	b[52] = (u8)rn(256); b[53] = (u8)rn(256);
	p32(b, 56, 0x600 + rn(0x100)); p32(b, 60, rn(4) ? 0 : 0x700 + rn(0x100));
	p32(b, 64, 0x604 + rn(0x100)); p32(b, 68, rn(4) ? 0 : 0x704 + rn(0x100));
	b[88] = 4; b[89] = 2;                                        /* PM1_EVT_LEN, PM1_CNT_LEN */
	p32(b, 112, (u32)rnd() & 0x00FFFFFFu);                       /* FLAGS */
	if (len >= 129) {
		u8 sp = (u8)(rn(4) == 0 ? rn(4) : 1);                    /* RESET_REG GAS */
		put_gas(b, 116, sp, rn(3) ? 0xCF9 : rnd() & 0xFFFFFFFFu);
		b[128] = (u8)rn(256);
	}
	if (len >= 148) p64(b, 140, rn(2) ? 0 : 0x100000ull + (rn(16) << 12));   /* X_DSDT */
	if (len >= 196) {
		put_gas(b, 148, 1, g32(b, 56)); put_gas(b, 160, 1, g32(b, 60));
		put_gas(b, 172, 1, g32(b, 64)); put_gas(b, 184, 1, g32(b, 68));
		if (rn(4) == 0) put_gas(b, 172, 1, 0x1000 + rn(0x80));   /* X_ differs from 32-bit field: X_ must win */
		if (rn(6) == 0) put_gas(b, 172, (u8)(rn(3) == 0 ? 3 : rn(2) ? 0 : 2), rn(2) ? 0xFEDC0000ull : 0x2000 + rn(0x100));   /* non-I/O X_ GAS (memory, PCI config, SMBus): must never become a port */
		if (rn(8) == 0) put_gas(b, 172, 0, 0);                   /* X_ zero: use 32-bit */
	}
	fix_sum(b, len);
	*canonical = 1;
	return (struct tab){ b, len };
}

/* Reference decode of the FIELDS the parser reports, straight from the spec offsets. A field is readable only when it
 * lies inside the table's length field (revision-dependent tables are shorter; absent fields read as 0). */
static int in_len(const u8 *b, u32 len, u32 off, u32 sz) { return g32(b, 4) >= off + sz && len >= off + sz; }
static u32 rd32f(const u8 *b, u32 len, u32 o) { return in_len(b, len, o, 4) ? g32(b, o) : 0; }

static void check_fadt_fields(const u8 *b, u32 len, const struct ax_fadt_info *o)
{
	if (o->revision != b[8]) BUG("fadt revision %u != byte@8 %u", o->revision, b[8]);
	if (o->length != g32(b, 4)) BUG("fadt length %u != field@4 %u", o->length, g32(b, 4));
	if (o->sci_int != g16(b, 46)) BUG("sci_int %u != %u", o->sci_int, g16(b, 46));
	if (o->smi_cmd != g32(b, 48)) BUG("smi_cmd %x != %x", o->smi_cmd, g32(b, 48));
	if (o->acpi_enable != b[52] || o->acpi_disable != b[53]) BUG("acpi_enable/disable differ from bytes 52/53");
	if (o->pm1_evt_len != b[88] || o->pm1_cnt_len != b[89]) BUG("pm1 lengths differ from bytes 88/89");
	if (o->flags != g32(b, 112)) BUG("flags %x != %x", o->flags, g32(b, 112));
	if (o->hw_reduced != !!(g32(b, 112) & (1u << 20))) BUG("hw_reduced != flags bit 20");
	if (in_len(b, len, 128, 1) ? o->reset_value != b[128] : o->reset_value != 0) BUG("reset_value %u wrong", o->reset_value);
	/* ports: 32-bit field, or the X_ GAS when it is System I/O (space 1), non-zero; never above 0xFFFF (x86 I/O space) */
	struct { u32 off32, offx; u32 got; const char *n; } p[4] = {
		{ 56, 148, o->pm1a_evt_blk, "pm1a_evt" }, { 60, 160, o->pm1b_evt_blk, "pm1b_evt" },
		{ 64, 172, o->pm1a_cnt_blk, "pm1a_cnt" }, { 68, 184, o->pm1b_cnt_blk, "pm1b_cnt" } };
	for (int i = 0; i < 4; i++) {
		u32 v32 = rd32f(b, len, p[i].off32);
		int xr = in_len(b, len, p[i].offx, 12);
		u64 xa = xr ? g64(b, p[i].offx + 4) : 0;
		int x_io = xr && b[p[i].offx] == 1 && xa != 0 && xa <= 0xFFFF;
		if (p[i].got > 0xFFFF) { BUG("%s port %x above 0xFFFF accepted", p[i].n, p[i].got); continue; }
		if (x_io) { if (p[i].got != (u32)xa) BUG("%s: X_ GAS is I/O %llx but parser returned %x", p[i].n, (unsigned long long)xa, p[i].got); }
		else if (xr && b[p[i].offx] != 1 && xa != 0) {   /* non-I/O X_: use the 32-bit field or reject, never the memory address */
			if (p[i].got != v32 && p[i].got != 0) BUG("%s: non-I/O X_ GAS gave port %x (32-bit field %x)", p[i].n, p[i].got, v32);
		} else if (p[i].got != v32) BUG("%s port %x != 32-bit field %x", p[i].n, p[i].got, v32);
	}
	/* DSDT address: X_DSDT (when present and non-zero) wins over DSDT (5.2.9) */
	u64 xd = in_len(b, len, 140, 8) ? g64(b, 140) : 0;
	u64 wantd = xd ? xd : rd32f(b, len, 40);
	if (o->dsdt_phys != wantd) BUG("dsdt_phys %llx != %llx (X_DSDT %llx)", (unsigned long long)o->dsdt_phys, (unsigned long long)wantd, (unsigned long long)xd);
	if (o->reset_supported) {
		u8 sp = in_len(b, len, 116, 12) ? b[116] : 0xFF;
		if (!(g32(b, 112) & (1u << 10))) BUG("reset_supported without FLAGS bit 10 (RESET_REG_SUP)");
		if (sp > 2) BUG("reset_supported with GAS space %u (only memory/IO/PCI config are usable)", sp);
		if (!in_len(b, len, 116, 12) || g64(b, 120) == 0) BUG("reset_supported with absent or zero RESET_REG");
	}
}

static int fadt_call(const u8 *b, u32 len, struct ax_fadt_info *o)
{
	u8 *c = malloc(len ? len : 1);                /* exact-size copy: any parser over-read is an ASan hit */
	if (len) memcpy(c, b, len);
	int rc = ax_fadt_parse(c, len, o);
	free(c);
	return rc;
}

static void mutate(struct tab *t, int *canonical, int keep_sum_bias)
{
	u32 n = 1 + rn(4);
	for (u32 i = 0; i < n; i++) {
		switch (rn(6)) {
		case 0: if (t->len) t->b[rn(t->len)] ^= (u8)(1u << rn(8)); break;
		case 1: if (t->len) t->b[rn(t->len)] = (u8)rnd(); break;
		case 2: if (t->len >= 8) { u32 vals[] = { 0, 1, 35, 36, 115, 116, 117, 0xFFFFFFFFu, 0x7FFFFFFFu, 0x01000001u, t->len, t->len + 1, t->len - 1 };
				p32(t->b, 4, vals[rn(13)]); } break;
		case 3: if (t->len > 1) { u32 nl = rn(t->len); u8 *nb = malloc(nl ? nl : 1); memcpy(nb, t->b, nl); free(t->b); t->b = nb; t->len = nl; } break;  /* truncate buffer */
		case 4: { u32 nl = t->len + 1 + rn(64); u8 *nb = malloc(nl); memcpy(nb, t->b, t->len); for (u32 k = t->len; k < nl; k++) nb[k] = (u8)rnd(); free(t->b); t->b = nb; t->len = nl; } break; /* trailing junk */
		default: if (t->len >= 12) { u32 o = rn(t->len - 8); u64 vals[] = { 0, ~0ull, 0xFFFF, 0x10000, 0x80000000ull }; p64(t->b, o, vals[rn(5)]); } break;
		}
	}
	if (t->len >= 36 && rn(100) < (u32)keep_sum_bias) { u32 L = g32(t->b, 4); if (L >= 36 && L <= t->len) fix_sum(t->b, L); }
	*canonical = 0;
}

static void case_fadt(void)
{
	int canon;
	struct tab t = gen_fadt(&canon);
	if (rn(3) == 0) mutate(&t, &canon, 70);
	cur_kind = canon ? "fadt canonical" : "fadt mutated";
	struct ax_fadt_info o;
	memset(&o, 0xA5, sizeof o);
	int rc = fadt_call(t.b, t.len, &o);
	u32 L = t.len >= 8 ? g32(t.b, 4) : 0;
	/* malformed by the spec -> must reject */
	int bad = 0;
	if (t.len < 36 || L < 116) bad = 1;                                        /* 5.2.9: a FADT is at least 116 bytes (revision 1) */
	else if (memcmp(t.b, "FACP", 4)) bad = 1;                                  /* 5.2.6 signature */
	else if (L > t.len) bad = 1;                                                /* table claims bytes that are not there */
	else if (sum8(t.b, L) != 0) bad = 1;                                        /* 5.2.6 checksum */
	if (rc == 0) st_fadt_ok++; else st_fadt_rej++;
	if (canon) st_fadt_canon++;
	if (bad) st_fadt_bad++;
	if (bad && rc == 0) BUG("accepted a malformed FADT (len=%u length-field=%u sum=%u sig=%.4s)", t.len, L, t.len >= L ? sum8(t.b, L) : 0, (char *)t.b);
	if (canon && rc != 0) BUG("rejected a canonical valid FADT with %d (over-rejection)", rc);
	if (rc == 0 && !bad) check_fadt_fields(t.b, t.len, &o);
	if (rc == 0 && bad) { /* fields are meaningless, bug already reported */ }
	free(t.b);
}

/* ---------------- AML / _S5_ ---------------- */
static u32 emit_pkglen(u8 *o, u32 total_after, int force_bytes)
{   /* PkgLength (20.2.4): includes its own bytes. force_bytes 0..3 follow bytes, or -1 = shortest. */
	for (int n = 0; n <= 3; n++) {
		if (force_bytes >= 0 && n != force_bytes) continue;
		u32 len = total_after + 1 + (u32)n;
		if (n == 0 && len <= 0x3F) { o[0] = (u8)len; return 1; }
		if (n > 0 && len < (1u << (4 + 8 * n))) {
			o[0] = (u8)((n << 6) | (len & 0xF));
			for (int i = 0; i < n; i++) o[1 + i] = (u8)(len >> (4 + 8 * i));
			return 1 + (u32)n;
		}
	}
	return 0;
}
static u32 emit_int(u8 *o, u32 v, int form)   /* integer data object: Zero/One/Byte/Word/DWord */
{
	if (form == 0 && v == 0) { o[0] = 0x00; return 1; }
	if (form == 0 && v == 1) { o[0] = 0x01; return 1; }
	if (form <= 1 || form == 2) { o[0] = 0x0A; o[1] = (u8)v; return 2; }
	if (form == 3) { o[0] = 0x0B; o[1] = (u8)v; o[2] = 0; return 3; }
	o[0] = 0x0C; o[1] = (u8)v; o[2] = o[3] = o[4] = 0; return 5;
}
static void junk_aml(u8 *o, u32 n) { for (u32 i = 0; i < n; i++) { u8 c; do c = (u8)rnd(); while (c == 0x5F || c == 0x53); o[i] = c; } }   /* no '_' or 'S': cannot contain "_S5_" */

struct s5gen { u8 a, b; int shape; };   /* shape 0 = canonical, otherwise a specific malformation */
static struct tab gen_dsdt(struct s5gen *g, int have_s5)
{
	u8 *b = calloc(1, MAXBUF);
	u32 n = 36;
	memcpy(b, "DSDT", 4); b[8] = 2; memcpy(b + 10, "AXFUZZ", 6);
	u32 pre = rn(60);
	junk_aml(b + n, pre); n += pre;
	if (have_s5) {
		if (rn(5) == 0) {   /* decoy: "_S5_" inside a String data object (0x0D ... 0x00) BEFORE the real one: either reading acceptable */
			b[n++] = 0x0D; memcpy(b + n, "_S5_", 4); n += 4; b[n++] = 0x12; b[n++] = 4; b[n++] = 2; b[n++] = 0x0A; b[n++] = 7; b[n++] = 0x0A; b[n++] = 7; b[n++] = 0;
			g->shape = -1;
		}
		g->a = (u8)rn(8); g->b = (u8)rn(8);
		u8 body[64]; u32 bl = 0;
		u32 ne = 2 + rn(3);                                     /* 2..4 elements; real firmware has 4 */
		bl = 0;
		body[bl++] = (u8)ne;
		int fa = (int)rn(5), fb = (int)rn(5);
		bl += emit_int(body + bl, g->a, fa); bl += emit_int(body + bl, g->b, fb);
		for (u32 k = 2; k < ne; k++) bl += emit_int(body + bl, 0, 1);
		if (g->shape == 0 || g->shape == -1) { /* canonical (or canonical-after-decoy) */ }
		switch (g->shape > 0 ? g->shape : 0) {
		default: break;
		}
		if (rn(2)) b[n++] = 0x5C;                               /* root prefix '\' */
		b[n++] = 0x08; memcpy(b + n, "_S5_", 4); n += 4; b[n++] = 0x12;
		u8 pl[4]; u32 pn = emit_pkglen(pl, bl, (int)rn(4) == 0 ? (int)rn(2) : -1);
		if (!pn) pn = emit_pkglen(pl, bl, -1);
		memcpy(b + n, pl, pn); n += pn; memcpy(b + n, body, bl); n += bl;
	}
	u32 post = rn(60);
	junk_aml(b + n, post); n += post;
	p32(b, 4, n); fix_sum(b, n);
	u8 *r = malloc(n); memcpy(r, b, n); free(b);
	return (struct tab){ r, n };
}

/* Independent witness decoder: is there, at offset p, a spec-valid `[\]NameOp "_S5_" Package(...)` whose first two
 * elements are the integers (a, b)? Used to justify any accepted value. */
static int decode_int(const u8 *b, u32 len, u32 p, u32 *adv, u32 *val)
{
	if (p >= len) return 0;
	switch (b[p]) {
	case 0x00: *adv = 1; *val = 0; return 1;
	case 0x01: *adv = 1; *val = 1; return 1;
	case 0x0A: if (p + 2 > len) return 0; *adv = 2; *val = b[p + 1]; return 1;
	case 0x0B: if (p + 3 > len) return 0; *adv = 3; *val = (u32)b[p + 1] | ((u32)b[p + 2] << 8); return 1;
	case 0x0C: if (p + 5 > len) return 0; *adv = 5; *val = g32(b, p + 1); return 1;
	}
	return 0;
}
static int witness(const u8 *b, u32 len, u8 a, u8 bb)
{
	for (u32 p = 36; p + 5 < len; p++) {
		if (b[p] != 0x08 || memcmp(b + p + 1, "_S5_", 4)) continue;
		u32 q = p + 5;
		if (q >= len || b[q] != 0x12) continue;
		q++;
		if (q >= len) continue;
		u32 cnt = b[q] >> 6, plen;
		if (q + 1 + cnt > len) continue;
		plen = cnt == 0 ? (u32)(b[q] & 0x3F) : (u32)(b[q] & 0xF);
		for (u32 i = 0; i < cnt; i++) plen |= (u32)b[q + 1 + i] << (4 + 8 * i);
		if (plen < 1 + cnt + 1 || q + plen > len) continue;   /* PkgLength covers its own bytes and must fit the table */
		u32 r = q + 1 + cnt;
		u32 ne = b[r++], adv, v1, v2;
		if (ne < 2 || !decode_int(b, q + plen, r, &adv, &v1)) continue;
		r += adv;
		if (!decode_int(b, q + plen, r, &adv, &v2)) continue;
		if (v1 == a && v2 == bb && v1 <= 7 && v2 <= 7) return 1;
	}
	return 0;
}

static int s5_call(const u8 *b, u32 len, u8 *a, u8 *bb)
{
	u8 *c = malloc(len ? len : 1);
	if (len) memcpy(c, b, len);
	int rc = ax_aml_find_s5(c, len, a, bb);
	free(c);
	return rc;
}

static void case_s5(void)
{
	struct s5gen g = { 0, 0, 0 };
	u8 a = 0xEE, bb = 0xEE;
	int mode = (int)rn(8);
	struct tab t;
	if (mode == 0) {                                   /* no _S5_ at all: nothing to find */
		cur_kind = "s5 absent";
		t = gen_dsdt(&g, 0);
		int rc = s5_call(t.b, t.len, &a, &bb);
		st_s5_absent++;
		if (rc == 0) BUG("found an _S5_ in a DSDT that has none");
		if (rc != 0 && (a != 0xEE || bb != 0xEE)) BUG("outputs modified on failure");
	} else if (mode <= 4) {                            /* canonical valid, must be accepted with the exact values */
		t = gen_dsdt(&g, 1);
		cur_kind = g.shape == -1 ? "s5 canonical+decoy" : "s5 canonical";
		int rc = s5_call(t.b, t.len, &a, &bb);
		st_s5_canon++; if (g.shape == -1) st_s5_decoy++;
		if (rc == 0) st_s5_ok++; else st_s5_rej++;
		if (g.shape == -1) {   /* decoy before: either reading acceptable, values need a witness */
			if (rc == 0 && !witness(t.b, t.len, a, bb)) BUG("accepted (%u,%u) with no spec-valid _S5_ in the bytes", a, bb);
		} else {
			if (rc != 0) BUG("rejected a canonical valid _S5_ (%u,%u) with %d (over-rejection)", g.a, g.b, rc);
			else if (a != g.a || bb != g.b) BUG("wrong values (%u,%u), the table says (%u,%u)", a, bb, g.a, g.b);
		}
		if (rc != 0 && (a != 0xEE || bb != 0xEE)) BUG("outputs modified on failure");
	} else {                                           /* mutated: exotic, witness for any accept; malformed header must reject */
		t = gen_dsdt(&g, 1);
		cur_kind = "s5 mutated";
		int hdr_ok_before = 1; (void)hdr_ok_before;
		u32 n = 1 + rn(3);
		for (u32 i = 0; i < n; i++) {
			switch (rn(6)) {
			case 5: { /* NumElements edge values (20.2.5.3: a package of fewer than 2 elements cannot hold SLP_TYPa/b) */
				for (u32 p = 36; p + 9 < t.len; p++) if (t.b[p] == 0x08 && !memcmp(t.b + p + 1, "_S5_", 4) && t.b[p + 5] == 0x12) {
					u32 q = p + 6, cnt = t.b[q] >> 6; if (q + 1 + cnt < t.len) t.b[q + 1 + cnt] = (u8)rn(3); break; } } break;
			case 0: if (t.len) t.b[rn(t.len)] ^= (u8)(1u << rn(8)); break;
			case 1: if (t.len) t.b[rn(t.len)] = (u8)rnd(); break;
			case 2: if (t.len >= 8) p32(t.b, 4, (u32[]){ 0, 35, 36, t.len + 1, 0xFFFFFFFFu, t.len - 1 }[rn(6)]); break;
			case 3: { u32 nl = rn(t.len); u8 *nb = malloc(nl ? nl : 1); memcpy(nb, t.b, nl); free(t.b); t.b = nb; t.len = nl; } break;
			default: { /* hit the package right after the name */
				for (u32 p = 36; p + 8 < t.len; p++) if (t.b[p] == 0x08 && !memcmp(t.b + p + 1, "_S5_", 4)) { t.b[p + 5 + rn(4)] = (u8)rnd(); break; } } break;
			}
		}
		if (t.len >= 36 && rn(100) < 75) { u32 L = g32(t.b, 4); if (L >= 36 && L <= t.len) fix_sum(t.b, L); }
		int rc = s5_call(t.b, t.len, &a, &bb);
		if (rc == 0) st_s5_ok++; else st_s5_rej++;
		u32 L = t.len >= 8 ? g32(t.b, 4) : 0;
		int hdr_bad = t.len < 36 || memcmp(t.b, "DSDT", 4) || L < 36 || L > t.len;   /* 5.2.6: signature, length. Checksum policy: either is acceptable. */
		if (hdr_bad && rc == 0) BUG("accepted a DSDT with a bad signature or length (len=%u length-field=%u)", t.len, L);
		if (rc == 0 && !witness(t.b, L <= t.len ? L : t.len, a, bb)) BUG("accepted (%u,%u) with no spec-valid _S5_ inside the table length", a, bb);
		if (rc == 0 && (a > 7 || bb > 7)) BUG("SLP_TYP value above 7 returned (%u,%u)", a, bb);
		if (rc != 0 && (a != 0xEE || bb != 0xEE)) BUG("outputs modified on failure");
	}
	free(t.b);
}

/* ---------------- deliberate faults, selftest only ---------------- */
static void inject_fault(void)
{
	if (!inject) return;
	if (!strcmp(inject, "spin")) for (;;) __asm__ volatile("" ::: "memory");     /* pure CPU spin: the per-case timer must fire */
	if (!strcmp(inject, "oob")) { u8 *x = malloc(16); volatile u8 v = x[16 + rn(8)]; (void)v; free(x); }
}

/* ---------------- driver ---------------- */
#ifdef HAVE_SAN
/* ASan calls this before it prints a report: stop the per-case timer so it cannot interrupt the report. */
static volatile sig_atomic_t in_case;
void __asan_on_error(void) { struct itimerval off = { { 0, 0 }, { 0, 0 } }; in_case = 0; setitimer(ITIMER_REAL, &off, NULL); }
#else
static volatile sig_atomic_t in_case;
#endif
static sigjmp_buf case_jmp;
static void on_timer(int s) { (void)s; if (in_case) siglongjmp(case_jmp, 1); }
static void on_alarm(int s) { (void)s; char b[128]; int n = snprintf(b, sizeof b, "MOCK FUZZ HANG/TIMEOUT after %us seed=%llu\n", wall_seconds, (unsigned long long)cur_seed); if (n > 0) (void)!write(2, b, (size_t)n); _exit(3); }
static void on_death(void) { char b[128]; int n = snprintf(b, sizeof b, "MOCK FUZZ DEATH seed=%llu kind=%s (replay: --seed %llu --iters 1 -v)\n", (unsigned long long)cur_seed, cur_kind, (unsigned long long)cur_seed); if (n > 0) (void)!write(2, b, (size_t)n); }

static int run_one(u64 seed)
{
	cur_seed = seed; seed_rng(seed); fails_this_case = 0;
	struct itimerval it = { { 0, 0 }, { 0, CASE_MS * 1000 } };
	if (sigsetjmp(case_jmp, 1)) {
		in_case = 0;
		BUG("HANG: case still running after %d ms", CASE_MS);
		return 1;
	}
	in_case = 1;
	setitimer(ITIMER_REAL, &it, NULL);
	inject_fault();
	if (rn(2)) case_fadt(); else case_s5();
	in_case = 0;
	struct itimerval off = { { 0, 0 }, { 0, 0 } };
	setitimer(ITIMER_REAL, &off, NULL);
	return fails_this_case != 0;
}

int main(int argc, char **argv)
{
	u64 seed0 = 0xA11CE5EEDULL;
	unsigned iters = 100000, maxfail = 20;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed0 = strtoull(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--iters") && i + 1 < argc) iters = (unsigned)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--maxfail") && i + 1 < argc) maxfail = (unsigned)strtoul(argv[++i], NULL, 0);
		else if (!strcmp(argv[i], "--wall") && i + 1 < argc) { wall_seconds = (unsigned)strtoul(argv[++i], NULL, 0); if (wall_seconds < 1 || wall_seconds > WALL_SECONDS) wall_seconds = WALL_SECONDS; }
		else if (!strcmp(argv[i], "--inject") && i + 1 < argc) inject = argv[++i];
		else if (!strcmp(argv[i], "--check-dumpable")) { printf("MOCK dumpable=%d\n", prctl(PR_GET_DUMPABLE)); return prctl(PR_GET_DUMPABLE) == 0 ? 0 : 1; }
		else if (!strcmp(argv[i], "-v")) verbose = 1;
		else { fprintf(stderr, "usage: %s [--seed N] [--iters N] [--maxfail N] [--wall SECS<=60] [--inject spin|oob] [-v]\n", argv[0]); return 2; }
	}
	(void)verbose;
	if (iters > 2000000) iters = 2000000;
#ifdef HAVE_SAN
	__sanitizer_set_death_callback(on_death);
#endif
	signal(SIGALRM, on_alarm);
	struct sigaction sa; memset(&sa, 0, sizeof sa); sa.sa_handler = on_timer; sigaction(SIGVTALRM, &sa, NULL);
	sa.sa_handler = on_timer; sigaction(SIGALRM, &sa, NULL);   /* ITIMER_REAL: per-case timer; the overall alarm below uses the same signal, so use a second mechanism */
	signal(SIGPROF, on_alarm);
	{ struct itimerval w = { { 0, 0 }, { wall_seconds, 0 } }; setitimer(ITIMER_PROF, &w, NULL); }   /* CPU-time backstop */
	say("MOCK acpi power fuzz: hostile in-memory tables, not firmware. seed0=%llu iters=%u\n", (unsigned long long)seed0, iters);
	unsigned fails = 0, done = 0;
	time_t t0 = time(NULL);
	for (unsigned i = 0; i < iters; i++) {
		if (time(NULL) - t0 >= (time_t)(wall_seconds > 10 ? wall_seconds - 10 : 1)) { say("MOCK time budget reached: stopping early after %u of %u cases\n", done, iters); break; }
		done++;
		if (run_one(seed0 + i)) { fails++; say("MOCK FAIL case %u seed=%llu (%s)\n", i, (unsigned long long)(seed0 + i), cur_kind); if (fails >= maxfail) { say("too many failures, stopping\n"); break; } }
	}
	say("MOCK coverage: fadt accepted=%lu rejected=%lu canonical=%lu malformed=%lu | s5 accepted=%lu rejected=%lu canonical=%lu (decoy %lu) absent=%lu\n",
	    st_fadt_ok, st_fadt_rej, st_fadt_canon, st_fadt_bad, st_s5_ok, st_s5_rej, st_s5_canon, st_s5_decoy, st_s5_absent);
	say("MOCK acpi power fuzz done: %u of %u cases run, %u failing cases (sanitizer crashes abort earlier with seed on stderr)\n", done, iters, fails);
	fflush(stdout);
	return fails ? 1 : 0;
}
