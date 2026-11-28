/* SPDX-License-Identifier: MIT */
#ifndef HOST_ALLOC_H
#define HOST_ALLOC_H
#include <stdint.h>
extern long host_outstanding;
extern long host_fail_after;
extern uint64_t host_now; /* value returned by ax_time_now() */
#endif
