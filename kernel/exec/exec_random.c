/* SPDX-License-Identifier: GPL-3.0-only */
/* AT_RANDOM source for the loader glue (T008, L05-W13). Own translation unit on purpose: <ax/random.h> pulls in sched.h
 * (via random_lock.h), which redefines AX_KSTACK_SIZE that <ax/paging.h> (exec_glue.c) already defines, so the two must not
 * share a unit. Compiled only with -DAX_EXEC_ENABLE like the rest of the glue. */
#ifdef AX_EXEC_ENABLE
#include <stdint.h>
#include <stddef.h>
#include "ax/exec.h"
#include "ax/random.h"
#include "ax/syscall.h"
#include "ax/log.h"

static int warned_unseeded;   /* one warning per boot, not per exec */

int ax_exec_fill_at_random(uint8_t out[16])
{
    /* AT_RANDOM (16 bytes; musl seeds its stack canary and pointer guard from them). Secure first; on -EAGAIN (RNG not seeded yet)
     * the DEFAULT is to fail the exec with -EAGAIN; only with -DAX_EXEC_INSECURE_AT_RANDOM (test builds) retry with AX_RNG_INSECURE. Any other
     * error is returned to the caller unchanged (exec fails, nothing is mapped yet); a success count other than 16 is -EIO. */
    long rr = ax_rng_getrandom(out, 16, 0);
    int insecure = 0;
#ifdef AX_EXEC_INSECURE_AT_RANDOM   /* TEST BUILDS ONLY (policy, JJ decides later): without the flag an unseeded pool fails the exec with -EAGAIN */
    if (rr == -AX_EAGAIN) { rr = ax_rng_getrandom(out, 16, AX_RNG_INSECURE); insecure = 1; }
#endif
    if (rr < 0) return (int)rr;
    if (rr != (long)16) return -AX_EIO;
#ifdef AX_EXEC_TEST_ZERO_RANDOM   /* TEST-ONLY mutation (never set in a normal build): the QEMU selftest must then FAIL (rc 35) */
    for (unsigned i = 0; i < 16; i++) out[i] = 0;
#endif
    if (insecure && !warned_unseeded) { warned_unseeded = 1; ax_log(AX_LOG_WARN, "exec: AT_RANDOM from an unseeded pool (insecure bytes)"); }
    return 0;
}
#endif /* AX_EXEC_ENABLE */
