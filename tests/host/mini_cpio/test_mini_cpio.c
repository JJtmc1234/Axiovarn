/* SPDX-License-Identifier: MIT */
/* Host test for ax_mini_cpio_find. argv[1] = a real newc archive made by cpio, argv[2] = scratch dir.
 * The archive holds: ./init ("hello init\n"), ./sbin/tool, ./empty (0 bytes), ./etc/one ("x"), ./dir (directory). */
#include <ax/mini_cpio.h>
#include <sys/prctl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A UBSan -fno-sanitize-recover failure aborts the process (SIGABRT). Make it non-dumpable before main so
 * systemd-coredump never logs it or pops up a notification on the desktop. */
__attribute__((constructor)) static void no_dump(void) { prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); }

static int fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)

static void put8(char *p, uint32_t v) { sprintf(p, "%08X", v); }

/* Build one newc entry at out, return its total (4-aligned) size. */
static size_t mk(uint8_t *out, const char *name, uint32_t mode, const void *data, uint32_t dlen)
{
	char h[111];
	size_t nlen = strlen(name) + 1, n = 0;

	memset(h, '0', 110);
	memcpy(h, "070701", 6);
	put8(h + 6 + 8 * 1, mode);
	put8(h + 6 + 8 * 6, dlen);
	put8(h + 6 + 8 * 11, (uint32_t)nlen);
	memcpy(out, h, 110); n = 110;
	memcpy(out + n, name, nlen); n += nlen;
	while (n & 3) out[n++] = 0;
	if (dlen) memcpy(out + n, data, dlen);
	n += dlen;
	while (n & 3) out[n++] = 0;
	return n;
}

int main(int argc, char **argv)
{
	static uint8_t arc[4096];
	const void *d; size_t s, n;
	FILE *f;
	uint8_t *real;
	size_t rlen;

	if (argc < 3) return 2;
	f = fopen(argv[1], "rb");
	if (!f) return 2;
	real = malloc(1 << 20);
	rlen = fread(real, 1, 1 << 20, f);
	fclose(f);
	CHECK(rlen > 200);

	/* real cpio archive */
	CHECK(ax_mini_cpio_find(real, rlen, "init", &d, &s) == 0 && s == 11 && memcmp(d, "hello init\n", 11) == 0);
	CHECK((const uint8_t *)d >= real && (const uint8_t *)d + s <= real + rlen);   /* points into the buffer */
	CHECK(ax_mini_cpio_find(real, rlen, "/init", &d, &s) == 0 && s == 11);
	CHECK(ax_mini_cpio_find(real, rlen, "./init", &d, &s) == 0 && s == 11);
	CHECK(ax_mini_cpio_find(real, rlen, "//./init", &d, &s) == 0 && s == 11);
	CHECK(ax_mini_cpio_find(real, rlen, "sbin/tool", &d, &s) == 0 && s == 15 && memcmp(d, "\177ELF", 4) == 0);
	CHECK(ax_mini_cpio_find(real, rlen, "empty", &d, &s) == 0 && s == 0);
	CHECK(ax_mini_cpio_find(real, rlen, "etc/one", &d, &s) == 0 && s == 1 && *(const char *)d == 'x');
	CHECK(ax_mini_cpio_find(real, rlen, "dir", &d, &s) == AX_MINI_CPIO_EISDIR);
	CHECK(ax_mini_cpio_find(real, rlen, "sbin", &d, &s) == AX_MINI_CPIO_EISDIR);
	CHECK(ax_mini_cpio_find(real, rlen, "ini", &d, &s) == AX_MINI_CPIO_ENOENT);       /* prefix of a name */
	CHECK(ax_mini_cpio_find(real, rlen, "initx", &d, &s) == AX_MINI_CPIO_ENOENT);     /* name is a prefix of it */
	CHECK(ax_mini_cpio_find(real, rlen, "nope", &d, &s) == AX_MINI_CPIO_ENOENT);
	CHECK(ax_mini_cpio_find(real, rlen, "TRAILER!!!", &d, &s) == AX_MINI_CPIO_ENOENT); /* never returned as a file */
	CHECK(ax_mini_cpio_find(real, rlen, "", &d, &s) == AX_MINI_CPIO_EINVAL);
	CHECK(ax_mini_cpio_find(real, rlen, "/", &d, &s) == AX_MINI_CPIO_EINVAL);
	CHECK(ax_mini_cpio_find(NULL, 10, "init", &d, &s) == AX_MINI_CPIO_EINVAL);
	CHECK(ax_mini_cpio_find(real, rlen, NULL, &d, &s) == AX_MINI_CPIO_EINVAL);
	CHECK(ax_mini_cpio_find(real, rlen, "init", NULL, &s) == AX_MINI_CPIO_EINVAL);
	CHECK(ax_mini_cpio_find(real, 0, "init", &d, &s) == AX_MINI_CPIO_EINVAL);          /* empty module */

	/* on error the outputs are untouched */
	d = (const void *)0x1234; s = 77;
	CHECK(ax_mini_cpio_find(real, rlen, "nope", &d, &s) != 0 && d == (const void *)0x1234 && s == 77);

	/* every truncation of the real archive must fail cleanly (ASan catches any out-of-bounds read) */
	{
		size_t cut, ok = 0;
		uint8_t *copy = malloc(rlen);   /* exact-size heap block: ASan redzone right after rlen */
		for (cut = 0; cut < rlen; cut++) {
			int r;
			memcpy(copy, real, cut);
			r = ax_mini_cpio_find(copy, cut, "init", &d, &s);
			if (r == 0) { ok++; CHECK(s == 11); }   /* only legal if init's data fully fits */
		}
		CHECK(ok > 0);   /* init is the first entry after its own header: it must be found before the cut kills the trailer */
		free(copy);
	}

	/* hand-made: bad magic, non-hex digit, missing NUL, huge file size, huge name size, no trailer, name not NUL ended */
	{
		size_t o = 0;
		uint8_t *e;
		memset(arc, 0, sizeof arc);
		o = mk(arc, "init", 0100755, "ABCD", 4);
		o += mk(arc + o, "TRAILER!!!", 0, NULL, 0);
		CHECK(ax_mini_cpio_find(arc, o, "init", &d, &s) == 0 && s == 4 && memcmp(d, "ABCD", 4) == 0);

		memcpy(arc + 3, "9", 1);                                   /* magic 070901 */
		CHECK(ax_mini_cpio_find(arc, o, "init", &d, &s) == AX_MINI_CPIO_EINVAL);
		memcpy(arc + 3, "7", 1);
		memcpy(arc, "070702", 6);                                  /* crc variant: refused */
		CHECK(ax_mini_cpio_find(arc, o, "init", &d, &s) == AX_MINI_CPIO_EINVAL);
		memcpy(arc, "070701", 6);

		arc[6 + 8 * 6 + 3] = 'G';                                  /* non-hex digit in filesize */
		CHECK(ax_mini_cpio_find(arc, o, "init", &d, &s) == AX_MINI_CPIO_EINVAL);
		put8((char *)arc + 6 + 8 * 6, 4);

		put8((char *)arc + 6 + 8 * 6, 0xFFFFFFFFu);                /* filesize 4 GiB: overflow-safe refusal */
		CHECK(ax_mini_cpio_find(arc, o, "init", &d, &s) == AX_MINI_CPIO_EINVAL);
		put8((char *)arc + 6 + 8 * 6, 4);

		put8((char *)arc + 6 + 8 * 11, 0xFFFFFFFFu);               /* namesize 4 GiB */
		CHECK(ax_mini_cpio_find(arc, o, "init", &d, &s) == AX_MINI_CPIO_EINVAL);
		put8((char *)arc + 6 + 8 * 11, 0);                         /* namesize 0 */
		CHECK(ax_mini_cpio_find(arc, o, "init", &d, &s) == AX_MINI_CPIO_EINVAL);
		put8((char *)arc + 6 + 8 * 11, 5);

		arc[110 + 4] = 'x';                                        /* name "initx" without NUL inside namesize 5 */
		CHECK(ax_mini_cpio_find(arc, o, "init", &d, &s) == AX_MINI_CPIO_EINVAL);
		arc[110 + 4] = 0;

		/* missing trailer: the archive is just one entry that is not the one we want */
		n = mk(arc, "other", 0100644, "z", 1);
		CHECK(ax_mini_cpio_find(arc, n, "init", &d, &s) == AX_MINI_CPIO_EINVAL);
		CHECK(ax_mini_cpio_find(arc, n, "other", &d, &s) == 0 && s == 1);   /* found before the missing trailer matters */

		/* the entry after the trailer is ignored */
		o = mk(arc, "TRAILER!!!", 0, NULL, 0);
		o += mk(arc + o, "init", 0100755, "Q", 1);
		CHECK(ax_mini_cpio_find(arc, o, "init", &d, &s) == AX_MINI_CPIO_ENOENT);

		/* symlink / device nodes are not files */
		o = mk(arc, "init", 0120777, "/bin/sh", 7);
		o += mk(arc + o, "TRAILER!!!", 0, NULL, 0);
		CHECK(ax_mini_cpio_find(arc, o, "init", &d, &s) == AX_MINI_CPIO_EISDIR);

		/* exact-size heap copy: an off-by-one read of the header or data is caught by ASan */
		o = mk(arc, "init", 0100755, "ABCD", 4);
		o += mk(arc + o, "TRAILER!!!", 0, NULL, 0);
		e = malloc(o);
		memcpy(e, arc, o);
		CHECK(ax_mini_cpio_find(e, o, "init", &d, &s) == 0 && s == 4);
		CHECK(ax_mini_cpio_find(e, o, "zzz", &d, &s) == AX_MINI_CPIO_ENOENT);
		free(e);
	}

	free(real);
	printf("mini_cpio: %d checks, %d failed\n", checks, fails);
	return fails ? 1 : 0;
}
