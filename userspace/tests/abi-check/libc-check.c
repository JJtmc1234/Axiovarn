/* Checks against glibc headers (separate TU: libc and kernel uapi headers clash). Run as a program:
 * dev_t macros vs <sys/sysmacros.h> over a table; ENOTSUP alias vs <errno.h>. Output AXV-TEST. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/sysmacros.h>
#include <ax/syscall.h>
#include <ax/abi_types.h>

#ifdef AX_NEG /* negative control: a deliberately wrong minor (drops the high bits); must make the run fail */
#undef AX_MINOR
#define AX_MINOR(d) ((uint32_t)((uint64_t)(d) & 0xffULL))
#endif

static int pass, fail;
static void t(const char *n, int ok) { printf("AXV-TEST %s abi_libc.%s\n", ok ? "PASS" : "FAIL", n); ok ? pass++ : fail++; }

int main(void) {
    static const unsigned long long majs[] = {0, 1, 8, 10, 136, 255, 4095, 4096, 65535, 0xfffff, 0x123456};
    static const unsigned long long mins[] = {0, 1, 7, 255, 256, 4095, 65535, 0xfffff, 0x100000, 0x12345678};
    printf("AXV-TEST BEGIN abi_libc\n");
    int ok_mk = 1, ok_ma = 1, ok_mi = 1;
    for (unsigned a = 0; a < sizeof majs / sizeof *majs; a++)
        for (unsigned b = 0; b < sizeof mins / sizeof *mins; b++) {
            dev_t h = makedev(majs[a], mins[b]);
            uint64_t m = AX_MKDEV(majs[a], mins[b]);
            if (m != (uint64_t)h) ok_mk = 0;
            if (AX_MAJOR(h) != major(h)) ok_ma = 0;
            if (AX_MINOR(h) != minor(h)) ok_mi = 0;
        }
    t("mkdev_matches_glibc_makedev", ok_mk);
    t("major_matches_glibc", ok_ma);
    t("minor_matches_glibc", ok_mi);
    t("mkdev_roundtrip_small", AX_MAJOR(AX_MKDEV(8, 1)) == 8 && AX_MINOR(AX_MKDEV(8, 1)) == 1);
    t("enotsup_alias", AX_ENOTSUP == ENOTSUP && AX_ENOTSUP == 95 && AX_ENOTSUP == AX_EOPNOTSUPP);
    t("edeadlk_enolck_euclean", AX_EDEADLK == EDEADLK && AX_ENOLCK == ENOLCK && AX_EUCLEAN == EUCLEAN);
    printf("AXV-TEST END abi_libc pass=%d fail=%d skip=0\n", pass, fail);
    return fail ? 1 : 0;
}
