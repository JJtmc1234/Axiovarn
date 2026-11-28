#ifndef AX_ALLOC_H
#define AX_ALLOC_H

#include <ax/types.h>

/* Declarations only. No implementation exists yet; L07 provides it. */

void *ax_alloc(usize size);
void  ax_free(void *ptr);

#endif
