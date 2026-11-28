/* COPY OF L16's CONTRACT (agent/L16-W02-T020 b2d30b6a, kernel/include/ax/random.h, the "ADDITIVE (L16, for L05's
 * getrandom handler)" part), only what the dispatcher test needs. Replace by `#include <ax/random.h>` when that header
 * is in main. Not an implementation of any RNG. */
#ifndef AX_RANDOM_CONTRACT_COPY_H
#define AX_RANDOM_CONTRACT_COPY_H
#define AX_RNG_NONBLOCK      1u
#define AX_RNG_RANDOM        2u
#define AX_RNG_INSECURE      4u
#define AX_RNG_GETRANDOM_MAX 256u
/* long ax_rng_getrandom(void *buf, size_t n, unsigned flags);
 *   n > 256 or (buf == NULL and n > 0) -> -AX_EINVAL; seeded -> fills, returns n;
 *   unseeded + INSECURE -> fills (NOT secure), returns n; unseeded without INSECURE -> -AX_EAGAIN (NONBLOCK or not). */
#endif
