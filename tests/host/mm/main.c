/* SPDX-License-Identifier: MIT */
#include "../axtest.h"
struct axt_state axt;
/* One binary per suite (heap.c and pmm.c both define ax_page_alloc). Pick with -DRUN_WALK / -DRUN_PMM / -DRUN_HEAP. */
#ifdef RUN_WALK
int run_mm_walk(void);
#endif
#ifdef RUN_PMM
int run_mm_pmm(void);
#endif
#ifdef RUN_HEAP
int run_mm_heap(void);
#endif
#ifdef RUN_MAP
int run_mm_map(void);
#endif
int main(void)
{
    int fail = 0;
#ifdef RUN_WALK
    fail += run_mm_walk();
#endif
#ifdef RUN_PMM
    fail += run_mm_pmm();
#endif
#ifdef RUN_HEAP
    fail += run_mm_heap();
#endif
#ifdef RUN_MAP
    fail += run_mm_map();
#endif
    return fail ? 1 : 0;
}
