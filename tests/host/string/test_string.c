/* SPDX-License-Identifier: MIT */
/* Compare kernel/lib/string.c against libc on random buffers and overlaps.
 * Our functions are renamed ax_* via rename.h; libc ones are called through
 * volatile pointers so the compiler cannot fold them. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define R(x) x
void *ax_memcpy(void *, const void *, size_t);
void *ax_memmove(void *, const void *, size_t);
void *ax_memset(void *, int, size_t);
int ax_memcmp(const void *, const void *, size_t);
size_t ax_strlen(const char *);
size_t ax_strnlen(const char *, size_t);
int ax_strcmp(const char *, const char *);
int ax_strncmp(const char *, const char *, size_t);
char *ax_strchr(const char *, int);

static void *(*volatile l_memmove)(void *, const void *, size_t) = memmove;
static void *(*volatile l_memset)(void *, int, size_t) = memset;
static int (*volatile l_memcmp)(const void *, const void *, size_t) = memcmp;
static size_t (*volatile l_strlen)(const char *) = strlen;
static size_t (*volatile l_strnlen)(const char *, size_t) = strnlen;
static int (*volatile l_strcmp)(const char *, const char *) = strcmp;
static int (*volatile l_strncmp)(const char *, const char *, size_t) = strncmp;
static char *(*volatile l_strchr)(const char *, int) = strchr;

static int fails;
#define CHECK(c, ...) do { if (!(c)) { if (fails++ < 10) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } } while (0)
static int sgn(int x) { return (x > 0) - (x < 0); }
static int rnd(int n) { return rand() % n; }

#define N 256
int main(void)
{
    srand(12345);
    for (int it = 0; it < 200000; it++) {
        unsigned char a[N + 16], b[N + 16], ref[N + 16];
        for (int i = 0; i < N + 16; i++) a[i] = rnd(4) ? rnd(256) : 'a' + rnd(3);
        memcpy(ref, a, sizeof a);

        /* memmove / memcpy (non-overlapping) with overlaps in both directions */
        int len = rnd(N / 2), so = rnd(N / 2), dof = rnd(N / 2);
        memcpy(b, a, sizeof a);
        ax_memmove(b + dof, b + so, len);
        l_memmove(ref + dof, ref + so, len);
        CHECK(memcmp(b, ref, sizeof b) == 0);

        unsigned char c1[N + 16], c2[N + 16];
        memset(c1, 0x55, sizeof c1); memset(c2, 0x55, sizeof c2);
        ax_memcpy(c1 + 3, a + 5, len); l_memmove(c2 + 3, a + 5, len);
        CHECK(memcmp(c1, c2, sizeof c1) == 0);

        /* memset */
        int v = rnd(512) - 128;
        memcpy(b, a, sizeof a); memcpy(ref, a, sizeof a);
        ax_memset(b + so, v, len); l_memset(ref + so, v, len);
        CHECK(memcmp(b, ref, sizeof b) == 0);

        /* memcmp */
        memcpy(b, a, sizeof a);
        if (rnd(2)) b[rnd(N)] ^= 1 + rnd(255);
        int n = rnd(N);
        CHECK(sgn(ax_memcmp(a, b, n)) == sgn(l_memcmp(a, b, n)));

        /* string functions: build NUL-terminated strings with unsigned bytes */
        char s[N], t[N];
        memcpy(s, a, N); memcpy(t, a, N);
        s[rnd(N)] = 0; s[N - 1] = 0; t[rnd(N)] = 0; t[N - 1] = 0;
        if (rnd(2)) { size_t k = l_strlen(s); if (k < N - 1) { memcpy(t, s, k + 1); } }
        CHECK(ax_strlen(s) == l_strlen(s));
        size_t m = rnd(N + 8);
        CHECK(ax_strnlen(s, m) == l_strnlen(s, m));
        CHECK(sgn(ax_strcmp(s, t)) == sgn(l_strcmp(s, t)));
        CHECK(sgn(ax_strncmp(s, t, m)) == sgn(l_strncmp(s, t, m)));
        int ch = rnd(300) - 20; if (rnd(8) == 0) ch = 0;
        CHECK(ax_strchr(s, ch) == l_strchr(s, ch));
    }
    /* edge cases */
    CHECK(ax_memcmp("a", "b", 0) == 0);
    CHECK(ax_strncmp("abc", "abd", 2) == 0);
    CHECK(ax_strcmp("\xff", "\x01") > 0);     /* unsigned compare */
    CHECK(ax_memcmp("\xff", "\x01", 1) > 0);
    CHECK(ax_strchr("abc", 0) != NULL && *ax_strchr("abc", 0) == 0);
    CHECK(ax_strchr("abc", 'z') == NULL);

    puts(fails ? "string host test: FAILED" : "string host test: PASS");
    return fails != 0;
}
