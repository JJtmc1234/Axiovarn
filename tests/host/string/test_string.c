/* SPDX-License-Identifier: MIT */
/* Compare kernel/lib/string.c (built into its own object with the symbols
 * renamed ax_*, see run.sh/rename.h) against the REAL libc. This file is
 * compiled WITHOUT rename.h, so memmove() etc. below are libc. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>

/* The sanitizer build uses -fno-sanitize-recover=all: a failure aborts the process. Make it non-dumpable
 * before main so systemd-coredump never logs it or raises a desktop notification. */
__attribute__((constructor)) static void no_dump(void) { prctl(PR_SET_DUMPABLE, 0, 0, 0, 0); }

void *ax_memcpy(void *, const void *, size_t);
void *ax_memmove(void *, const void *, size_t);
void *ax_memset(void *, int, size_t);
int ax_memcmp(const void *, const void *, size_t);
size_t ax_strlen(const char *);
size_t ax_strnlen(const char *, size_t);
int ax_strcmp(const char *, const char *);
int ax_strncmp(const char *, const char *, size_t);
char *ax_strchr(const char *, int);

/* libc reference, via volatile pointers so the compiler cannot fold or
 * substitute them. */
static void *(*volatile l_memmove)(void *, const void *, size_t) = memmove;
static void *(*volatile l_memset)(void *, int, size_t) = memset;
static int (*volatile l_memcmp)(const void *, const void *, size_t) = memcmp;
static size_t (*volatile l_strlen)(const char *) = strlen;
static size_t (*volatile l_strnlen)(const char *, size_t) = strnlen;
static int (*volatile l_strcmp)(const char *, const char *) = strcmp;
static int (*volatile l_strncmp)(const char *, const char *, size_t) = strncmp;
static char *(*volatile l_strchr)(const char *, int) = strchr;
/* Our functions via volatile pointers too, for the NULL/n=0 cases. */
static void *(*volatile a_memcpy)(void *, const void *, size_t) = ax_memcpy;
static void *(*volatile a_memmove)(void *, const void *, size_t) = ax_memmove;
static void *(*volatile a_memset)(void *, int, size_t) = ax_memset;
static int (*volatile a_memcmp)(const void *, const void *, size_t) = ax_memcmp;

static int fails;
#define CHECK(c) do { if (!(c)) { if (fails++ < 10) printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)
static int sgn(int x) { return (x > 0) - (x < 0); }
static int rnd(int n) { return rand() % n; }

#define N 256

static void random_loop(void)
{
    for (int it = 0; it < 200000; it++) {
        unsigned char a[N + 16], b[N + 16], ref[N + 16];
        for (int i = 0; i < N + 16; i++) a[i] = rnd(4) ? rnd(256) : 'a' + rnd(3);

        int len = rnd(N / 2), so = rnd(N / 2), dof = rnd(N / 2);
        memcpy(b, a, sizeof a); memcpy(ref, a, sizeof a);
        ax_memmove(b + dof, b + so, len);
        l_memmove(ref + dof, ref + so, len);
        CHECK(memcmp(b, ref, sizeof b) == 0);

        unsigned char c1[N + 16], c2[N + 16];
        memset(c1, 0x55, sizeof c1); memset(c2, 0x55, sizeof c2);
        ax_memcpy(c1 + 3, a + 5, len); l_memmove(c2 + 3, a + 5, len);
        CHECK(memcmp(c1, c2, sizeof c1) == 0);

        int v = rnd(512) - 128;
        memcpy(b, a, sizeof a); memcpy(ref, a, sizeof a);
        ax_memset(b + so, v, len); l_memset(ref + so, v, len);
        CHECK(memcmp(b, ref, sizeof b) == 0);

        memcpy(b, a, sizeof a);
        if (rnd(2)) b[rnd(N)] ^= 1 + rnd(255);
        int n = rnd(N);
        CHECK(sgn(ax_memcmp(a, b, n)) == sgn(l_memcmp(a, b, n)));

        char s[N], t[N];
        memcpy(s, a, N); memcpy(t, a, N);
        s[rnd(N)] = 0; s[N - 1] = 0; t[rnd(N)] = 0; t[N - 1] = 0;
        if (rnd(2)) { size_t k = l_strlen(s); if (k < N - 1) memcpy(t, s, k + 1); }
        CHECK(ax_strlen(s) == l_strlen(s));
        size_t m = rnd(N + 8);
        /* keep n within the string's buffer when it has no NUL before m */
        size_t sl = l_strlen(s);
        size_t mm = m > sl + 1 ? sl + 1 : m;
        CHECK(ax_strnlen(s, mm) == l_strnlen(s, mm));
        CHECK(sgn(ax_strcmp(s, t)) == sgn(l_strcmp(s, t)));
        size_t tl = l_strlen(t);
        size_t m2 = mm > tl + 1 ? tl + 1 : mm;
        CHECK(sgn(ax_strncmp(s, t, m2)) == sgn(l_strncmp(s, t, m2)));
        int ch = rnd(300) - 20; if (rnd(8) == 0) ch = 0;
        CHECK(ax_strchr(s, ch) == l_strchr(s, ch));
    }
}

/* memmove for every n 0..64 and src/dst offsets 0..100 in an exact-size
 * 192-byte heap arena (ASan sees any out-of-bounds access). */
static void memmove_exhaustive(void)
{
    unsigned char *x = malloc(192), *y = malloc(192);
    for (int n = 0; n <= 64; n++)
        for (int so = 0; so <= 100; so++)
            for (int d = 0; d <= 100; d++) {
                for (int i = 0; i < 192; i++) x[i] = y[i] = (unsigned char)(i * 7 + 1);
                ax_memmove(x + d, x + so, n);
                l_memmove(y + d, y + so, n);
                CHECK(memcmp(x, y, 192) == 0);
            }
    free(x); free(y);
}

static void edge_cases(void)
{
    /* n = 0 with NULL pointers must be a no-op */
    CHECK(a_memcpy(NULL, NULL, 0) == NULL);
    CHECK(a_memmove(NULL, NULL, 0) == NULL);
    CHECK(a_memset(NULL, 1, 0) == NULL);
    CHECK(a_memcmp(NULL, NULL, 0) == 0);

    /* strnlen/strncmp at the limit on exact-size unterminated buffers */
    char *u = malloc(8), *w = malloc(8);
    memset(u, 'x', 8); memset(w, 'x', 8);
    CHECK(ax_strnlen(u, 8) == 8);
    CHECK(ax_strnlen(u, 0) == 0);
    CHECK(ax_strncmp(u, w, 8) == 0);
    w[7] = 'y';
    CHECK(ax_strncmp(u, w, 7) == 0);
    CHECK(ax_strncmp(u, w, 8) < 0);
    free(u); free(w);

    /* comparisons are unsigned-byte, not signed char */
    CHECK(ax_strcmp("\x80", "\x7f") > 0);
    CHECK(ax_strncmp("\x80", "\x7f", 1) > 0);
    CHECK(ax_memcmp("\x80", "\x7f", 1) > 0);
    CHECK(ax_strcmp("\xff", "\x01") > 0);
    CHECK(ax_memcmp("a", "b", 0) == 0);
    CHECK(ax_strncmp("abc", "abd", 2) == 0);

    /* memset takes int, uses the low byte: 0x1ff -> 0xff */
    unsigned char *m = malloc(5);
    memset(m, 0, 5);
    ax_memset(m + 1, 0x1ff, 3);
    CHECK(m[0] == 0 && m[1] == 0xff && m[2] == 0xff && m[3] == 0xff && m[4] == 0);
    free(m);

    /* strchr */
    CHECK(ax_strchr("abc", 0) != NULL && *ax_strchr("abc", 0) == 0);
    CHECK(ax_strchr("abc", 'z') == NULL);
    CHECK(ax_strchr("abc", 'b') != NULL);
    CHECK(ax_strchr("a\xff", 0x1ff) != NULL); /* c converted to char: 0xff */
}

int main(void)
{
    srand(12345);
    edge_cases();
    memmove_exhaustive();
    random_loop();
    puts(fails ? "string host test: FAILED" : "string host test: PASS");
    return fails != 0;
}
